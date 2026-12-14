// shaderbox: MIDI-driven generative shader player for Raspberry Pi (KMS/DRM + GLES2 + ALSA seq)
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <gbm.h>
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <alsa/asoundlib.h>

/* ---- MIDI map (CC numbers, channel ignored) ---- */
#define CC_DENSITY 21
#define CC_SPEED   22
#define CC_CHAOS   23
#define CC_PARAM   24
#define CC_INVERT  25   /* >=64 inverts */
#define CC_SEED    26   /* any value >0 re-seeds */
#define CC_SHADER  27   /* 0-127 spread across shaders */
#define FREE_BPM   120.0
#define MAX_SHADERS 8

static const char *shader_names[] = { "turbulent", "datablocks", "truchet" };
static const int n_shaders = 3;

static volatile sig_atomic_t quit;
static int verbose;
static void on_sig(int s) { (void)s; quit = 1; }
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }
static void die(const char *m) { fprintf(stderr, "shaderbox: %s\n", m); exit(1); }

/* ---------------- DRM / GBM / EGL ---------------- */
static int drm_fd;
static drmModeModeInfo mode;
static uint32_t crtc_id, conn_id;
static drmModeCrtc *saved_crtc;
static struct gbm_device *gbm;
static struct gbm_surface *gsurf;
static EGLDisplay dpy;
static EGLSurface esurf;
static EGLContext ectx;

static int open_drm(void) {
    char path[32];
    for (int i = 0; i < 4; i++) {
        snprintf(path, sizeof path, "/dev/dri/card%d", i);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        drmModeRes *r = drmModeGetResources(fd);
        if (r && r->count_connectors > 0) { drmModeFreeResources(r); return fd; }
        if (r) drmModeFreeResources(r);
        close(fd);
    }
    return -1;
}

static void init_drm(int want_w, int want_h) {
    drm_fd = open_drm();
    if (drm_fd < 0) die("no DRM device with outputs (is dtoverlay=vc4-kms-v3d set?)");
    drmModeRes *res = drmModeGetResources(drm_fd);
    drmModeConnector *conn = NULL;
    for (int i = 0; i < res->count_connectors; i++) {
        conn = drmModeGetConnector(drm_fd, res->connectors[i]);
        if (conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0) break;
        drmModeFreeConnector(conn); conn = NULL;
    }
    if (!conn) die("no connected display");
    conn_id = conn->connector_id;
    mode = conn->modes[0];
    for (int i = 0; i < conn->count_modes; i++)
        if (conn->modes[i].type & DRM_MODE_TYPE_PREFERRED) mode = conn->modes[i];
    for (int i = 0; i < conn->count_modes; i++)
        if (conn->modes[i].hdisplay == want_w && conn->modes[i].vdisplay == want_h) { mode = conn->modes[i]; break; }
    drmModeEncoder *enc = conn->encoder_id ? drmModeGetEncoder(drm_fd, conn->encoder_id) : NULL;
    if (enc && enc->crtc_id) crtc_id = enc->crtc_id;
    else {
        for (int e = 0; e < conn->count_encoders && !crtc_id; e++) {
            drmModeEncoder *en = drmModeGetEncoder(drm_fd, conn->encoders[e]);
            for (int c = 0; c < res->count_crtcs; c++)
                if (en->possible_crtcs & (1u << c)) { crtc_id = res->crtcs[c]; break; }
            drmModeFreeEncoder(en);
        }
    }
    if (enc) drmModeFreeEncoder(enc);
    if (!crtc_id) die("no CRTC");
    saved_crtc = drmModeGetCrtc(drm_fd, crtc_id);
    drmModeFreeConnector(conn);
    drmModeFreeResources(res);
    fprintf(stderr, "shaderbox: display %dx%d@%d\n", mode.hdisplay, mode.vdisplay, mode.vrefresh);
}

static void init_egl(void) {
    gbm = gbm_create_device(drm_fd);
    gsurf = gbm_surface_create(gbm, mode.hdisplay, mode.vdisplay, GBM_FORMAT_XRGB8888,
                               GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
    if (!gsurf) die("gbm_surface_create failed");
    dpy = eglGetDisplay((EGLNativeDisplayType)gbm);
    if (!eglInitialize(dpy, NULL, NULL)) die("eglInitialize failed");
    eglBindAPI(EGL_OPENGL_ES_API);
    EGLint attr[] = { EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
                      EGL_ALPHA_SIZE, 0, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE };
    EGLint n = 0; EGLConfig cfgs[64], cfg = NULL;
    eglChooseConfig(dpy, attr, cfgs, 64, &n);
    for (int i = 0; i < n; i++) {
        EGLint id; eglGetConfigAttrib(dpy, cfgs[i], EGL_NATIVE_VISUAL_ID, &id);
        if (id == GBM_FORMAT_XRGB8888) { cfg = cfgs[i]; break; }
    }
    if (!cfg) die("no matching EGL config");
    EGLint cattr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    ectx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, cattr);
    esurf = eglCreateWindowSurface(dpy, cfg, (EGLNativeWindowType)gsurf, NULL);
    if (ectx == EGL_NO_CONTEXT || esurf == EGL_NO_SURFACE) die("EGL context/surface failed");
    eglMakeCurrent(dpy, esurf, esurf, ectx);
}

static void fb_destroy(struct gbm_bo *bo, void *data) {
    uint32_t fb = (uint32_t)(uintptr_t)data;
    if (fb) drmModeRmFB(drm_fd, fb);
    (void)bo;
}
static uint32_t bo_fb(struct gbm_bo *bo) {
    void *d = gbm_bo_get_user_data(bo);
    if (d) return (uint32_t)(uintptr_t)d;
    uint32_t fb = 0;
    if (drmModeAddFB(drm_fd, gbm_bo_get_width(bo), gbm_bo_get_height(bo), 24, 32,
                     gbm_bo_get_stride(bo), gbm_bo_get_handle(bo).u32, &fb)) die("drmModeAddFB failed");
    gbm_bo_set_user_data(bo, (void *)(uintptr_t)fb, fb_destroy);
    return fb;
}
static void flip_done(int fd, unsigned f, unsigned s, unsigned u, void *data) { (void)fd; (void)f; (void)s; (void)u; *(int *)data = 0; }

static struct gbm_bo *cur_bo;
static void present(void) {
    eglSwapBuffers(dpy, esurf);
    struct gbm_bo *bo = gbm_surface_lock_front_buffer(gsurf);
    uint32_t fb = bo_fb(bo);
    if (!cur_bo) {
        if (drmModeSetCrtc(drm_fd, crtc_id, fb, 0, 0, &conn_id, 1, &mode)) die("drmModeSetCrtc failed (another program using the display?)");
    } else {
        int waiting = 1;
        if (drmModePageFlip(drm_fd, crtc_id, fb, DRM_MODE_PAGE_FLIP_EVENT, &waiting) == 0) {
            drmEventContext ev = { .version = 2, .page_flip_handler = flip_done };
            struct pollfd p = { .fd = drm_fd, .events = POLLIN };
            while (waiting && !quit) { if (poll(&p, 1, 100) > 0) drmHandleEvent(drm_fd, &ev); }
        }
        gbm_surface_release_buffer(gsurf, cur_bo);
    }
    cur_bo = bo;
}

static void shutdown_display(void) {
    if (saved_crtc) {
        drmModeSetCrtc(drm_fd, saved_crtc->crtc_id, saved_crtc->buffer_id, saved_crtc->x, saved_crtc->y, &conn_id, 1, &saved_crtc->mode);
        drmModeFreeCrtc(saved_crtc);
    }
    eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglTerminate(dpy);
}

/* ---------------- Shaders ---------------- */
static const char *vs_src =
    "attribute vec2 aPos; varying vec2 vUv;\n"
    "void main(){ vUv = aPos*0.5+0.5; gl_Position = vec4(aPos,0.0,1.0); }\n";
static const char *blit_src =
    "precision mediump float; varying vec2 vUv; uniform sampler2D uTex;\n"
    "void main(){ gl_FragColor = texture2D(uTex, vUv); }\n";
static const char *frag_header =
    "#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n"
    "varying vec2 vUv;\n"
    "uniform vec2 uRes;\n"       /* render size in pixels */
    "uniform float uTime;\n"     /* animation time, advances with clock x speed */
    "uniform float uBeat;\n"     /* beats since start (fractional) */
    "uniform float uPulse;\n"    /* 1 on each beat, decays to 0 */
    "uniform float uDensity;\n"  /* 0..1 */
    "uniform float uChaos;\n"    /* 0..1 */
    "uniform float uParam;\n"    /* 0..1, per shader */
    "uniform float uSeed;\n"
    "uniform float uInvert;\n"   /* 0 or 1 */
    "float hash12(vec2 p){ vec3 p3 = fract(vec3(p.xyx)*0.1031); p3 += dot(p3, p3.yzx+33.33); return fract((p3.x+p3.y)*p3.z); }\n"
    "vec4 finish(float v){ v = mix(v, 1.0-v, uInvert); return vec4(vec3(v),1.0); }\n"
    "vec4 finish3(vec3 c){ c = mix(c, 1.0-c, uInvert); return vec4(c,1.0); }\n"
    "#line 1\n";

typedef struct {
    GLuint prog;
    GLint uRes, uTime, uBeat, uPulse, uDensity, uChaos, uParam, uSeed, uInvert;
    time_t mtime;
    char path[512];
} Shader;

static GLuint compile(GLenum type, const char *a, const char *b, const char *name) {
    GLuint s = glCreateShader(type);
    const char *src[2] = { a, b ? b : "" };
    glShaderSource(s, 2, src, NULL);
    glCompileShader(s);
    GLint ok; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048]; glGetShaderInfoLog(s, sizeof log, NULL, log);
        fprintf(stderr, "shaderbox: compile error in %s:\n%s\n", name, log);
        glDeleteShader(s); return 0;
    }
    return s;
}
static GLuint link_prog(const char *fsa, const char *fsb, const char *name) {
    GLuint v = compile(GL_VERTEX_SHADER, vs_src, NULL, "vertex");
    GLuint f = compile(GL_FRAGMENT_SHADER, fsa, fsb, name);
    if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); return 0; }
    GLuint p = glCreateProgram();
    glAttachShader(p, v); glAttachShader(p, f);
    glBindAttribLocation(p, 0, "aPos");
    glLinkProgram(p);
    glDeleteShader(v); glDeleteShader(f);
    GLint ok; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { char log[2048]; glGetProgramInfoLog(p, sizeof log, NULL, log); fprintf(stderr, "shaderbox: link error in %s:\n%s\n", name, log); glDeleteProgram(p); return 0; }
    return p;
}

static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); rewind(f);
    char *b = malloc(n + 1);
    if (fread(b, 1, n, f) != (size_t)n) { free(b); fclose(f); return NULL; }
    b[n] = 0; fclose(f); return b;
}

static int load_shader(Shader *s) {
    struct stat st;
    if (stat(s->path, &st)) { fprintf(stderr, "shaderbox: missing %s\n", s->path); return 0; }
    s->mtime = st.st_mtime;
    char *src = read_file(s->path); if (!src) return 0;
    GLuint p = link_prog(frag_header, src, s->path);
    free(src);
    if (!p) return 0;
    if (s->prog) glDeleteProgram(s->prog);
    s->prog = p;
#define U(n) s->n = glGetUniformLocation(p, #n)
    U(uRes); U(uTime); U(uBeat); U(uPulse); U(uDensity); U(uChaos); U(uParam); U(uSeed); U(uInvert);
#undef U
    fprintf(stderr, "shaderbox: loaded %s\n", s->path);
    return 1;
}

/* ---------------- MIDI (ALSA sequencer) ---------------- */
static snd_seq_t *seq;
static int my_port;

typedef struct {
    float target[4], value[4];  /* density, speed, chaos, param */
    int invert, shader, pending_shader;
    float seed;
    int running, ext_clock;
    long ticks;
    double last_clock, tick_dt, last_clock_seen;
    double free_beat;
    int reset;
} State;
static State S;

static void try_connect(int client, int port) {
    if (client == snd_seq_client_id(seq) || client == SND_SEQ_CLIENT_SYSTEM) return;
    snd_seq_port_info_t *pi; snd_seq_port_info_alloca(&pi);
    if (snd_seq_get_any_port_info(seq, client, port, pi) < 0) return;
    unsigned caps = snd_seq_port_info_get_capability(pi);
    if ((caps & (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ)) != (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ)) return;
    if (caps & SND_SEQ_PORT_CAP_NO_EXPORT) return;
    if (snd_seq_connect_from(seq, my_port, client, port) == 0)
        fprintf(stderr, "shaderbox: MIDI in from %d:%d %s\n", client, port, snd_seq_port_info_get_name(pi));
}

static void init_midi(void) {
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_INPUT, SND_SEQ_NONBLOCK) < 0) { fprintf(stderr, "shaderbox: no ALSA sequencer, MIDI disabled\n"); seq = NULL; return; }
    snd_seq_set_client_name(seq, "shaderbox");
    my_port = snd_seq_create_simple_port(seq, "in", SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
                                         SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    snd_seq_connect_from(seq, my_port, SND_SEQ_CLIENT_SYSTEM, SND_SEQ_PORT_SYSTEM_ANNOUNCE);
    snd_seq_client_info_t *ci; snd_seq_port_info_t *pi;
    snd_seq_client_info_alloca(&ci); snd_seq_port_info_alloca(&pi);
    snd_seq_client_info_set_client(ci, -1);
    while (snd_seq_query_next_client(seq, ci) >= 0) {
        int c = snd_seq_client_info_get_client(ci);
        snd_seq_port_info_set_client(pi, c); snd_seq_port_info_set_port(pi, -1);
        while (snd_seq_query_next_port(seq, pi) >= 0) try_connect(c, snd_seq_port_info_get_port(pi));
    }
}

static void select_shader(int idx) { S.pending_shader = ((idx % n_shaders) + n_shaders) % n_shaders; }

static void handle_cc(int cc, int v) {
    float f = v / 127.0f;
    switch (cc) {
    case CC_DENSITY: S.target[0] = f; break;
    case CC_SPEED:   S.target[1] = f; break;
    case CC_CHAOS:   S.target[2] = f; break;
    case CC_PARAM:   S.target[3] = f; break;
    case CC_INVERT:  S.invert = v >= 64; break;
    case CC_SEED:    if (v > 0) S.seed = (float)(rand() % 1000); break;
    case CC_SHADER:  select_shader(v * n_shaders / 128); break;
    }
}

static void poll_midi(double now) {
    if (!seq) return;
    snd_seq_event_t *ev;
    int r;
    while ((r = snd_seq_event_input(seq, &ev)) >= 0 || r == -ENOSPC) {
        if (r < 0) continue;
        switch (ev->type) {
        case SND_SEQ_EVENT_PORT_START: try_connect(ev->data.addr.client, ev->data.addr.port); break;
        case SND_SEQ_EVENT_CONTROLLER: handle_cc(ev->data.control.param, ev->data.control.value); break;
        case SND_SEQ_EVENT_PGMCHANGE:  select_shader(ev->data.control.value); break;
        case SND_SEQ_EVENT_NOTEON:     if (ev->data.note.velocity) select_shader(ev->data.note.note); break;
        case SND_SEQ_EVENT_START:      S.ticks = 0; S.running = 1; S.reset = 1; S.last_clock = now; break;
        case SND_SEQ_EVENT_CONTINUE:   S.running = 1; break;
        case SND_SEQ_EVENT_STOP:       S.running = 0; break;
        case SND_SEQ_EVENT_SONGPOS:    S.ticks = (long)ev->data.control.value * 6; if (S.ticks == 0) S.reset = 1; break;
        case SND_SEQ_EVENT_RESET:      S.ticks = 0; S.reset = 1; break;
        case SND_SEQ_EVENT_CLOCK: {
            double dt = now - S.last_clock;
            if (S.ext_clock && dt > 0.002 && dt < 0.25) S.tick_dt += (dt - S.tick_dt) * 0.1;
            S.last_clock = now; S.last_clock_seen = now;
            if (!S.ext_clock) { S.ext_clock = 1; S.ticks = (long)(S.free_beat * 24.0); fprintf(stderr, "shaderbox: external clock detected\n"); }
            if (S.running) S.ticks++;
            break; }
        }
        if (verbose) {
            if (ev->type == SND_SEQ_EVENT_CONTROLLER) fprintf(stderr, "midi: cc %d = %d (ch %d)\n", ev->data.control.param, ev->data.control.value, ev->data.control.channel + 1);
            else if (ev->type != SND_SEQ_EVENT_CLOCK) fprintf(stderr, "midi: event type %d\n", ev->type);
        }
    }
}

static double current_beat(double now) {
    if (S.ext_clock && now - S.last_clock_seen > 2.0) {
        S.ext_clock = 0; S.running = 1;
        S.free_beat = S.ticks / 24.0;
        fprintf(stderr, "shaderbox: clock lost, free-running at %.0f BPM\n", FREE_BPM);
    }
    if (S.ext_clock) {
        double frac = S.running ? (now - S.last_clock) / S.tick_dt : 0.0;
        if (frac > 1.0) frac = 1.0;
        return (S.ticks + frac) / 24.0;
    }
    return S.free_beat;
}

/* ---------------- main ---------------- */
int main(int argc, char **argv) {
    const char *dir = "/opt/shaderbox/shaders";
    int scale = 2, want_w = 1280, want_h = 720;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) verbose = 1;
        else if (!strcmp(argv[i], "-d") && i + 1 < argc) dir = argv[++i];
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) scale = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &want_w, &want_h);
        else { fprintf(stderr, "usage: shaderbox [-v] [-d shader_dir] [-s scale] [-m WxH]\n"); return 1; }
    }
    if (scale < 1) scale = 1;
    signal(SIGINT, on_sig); signal(SIGTERM, on_sig);
    srand((unsigned)time(NULL));

    init_drm(want_w, want_h);
    init_egl();
    init_midi();

    int rw = mode.hdisplay / scale, rh = mode.vdisplay / scale;
    GLuint tex, fbo;
    glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, rw, rh, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) die("framebuffer incomplete");
    fprintf(stderr, "shaderbox: rendering at %dx%d\n", rw, rh);

    GLuint blit = link_prog(blit_src, NULL, "blit");
    if (!blit) die("blit shader failed");
    static const GLfloat quad[] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    GLuint vbo; glGenBuffers(1, &vbo); glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof quad, quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, 0);

    Shader sh[MAX_SHADERS] = {0};
    for (int i = 0; i < n_shaders; i++) {
        snprintf(sh[i].path, sizeof sh[i].path, "%s/%s.frag", dir, shader_names[i]);
        load_shader(&sh[i]);
    }

    for (int i = 0; i < 4; i++) S.target[i] = S.value[i] = 0.5f;
    S.seed = (float)(rand() % 1000);
    S.tick_dt = 60.0 / FREE_BPM / 24.0;
    S.running = 1;

    double t_prev = now_s(), anim = 0.0, prev_beat = 0.0, fps_t = t_prev;
    long frames = 0, last_whole_beat = 0;

    while (!quit) {
        double now = now_s(), dt = now - t_prev; t_prev = now;
        if (dt > 0.1) dt = 0.1;
        poll_midi(now);

        if (!S.ext_clock && S.running) S.free_beat += dt * FREE_BPM / 60.0;
        double beat = current_beat(now);
        if (S.reset) { anim = 0.0; prev_beat = beat; last_whole_beat = -1; S.reset = 0; }
        double db = beat - prev_beat; prev_beat = beat;
        if (db < 0) db = 0;

        float k = 1.0f - expf(-(float)dt * 8.0f);
        for (int i = 0; i < 4; i++) S.value[i] += (S.target[i] - S.value[i]) * k;
        double speed = 0.02 * pow(100.0, S.value[1]);  /* 0.02 .. 2 units per beat */
        anim += db * speed;

        long whole = (long)floor(beat);
        if (whole != last_whole_beat || !S.running) { S.shader = S.pending_shader; last_whole_beat = whole; }
        double ph = beat - floor(beat);
        float pulse = S.running ? (float)pow(1.0 - ph, 4.0) : 0.0f;

        if ((frames % 60) == 0)
            for (int i = 0; i < n_shaders; i++) {
                struct stat st;
                if (!stat(sh[i].path, &st) && st.st_mtime != sh[i].mtime) load_shader(&sh[i]);
            }

        Shader *s = &sh[S.shader];
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, rw, rh);
        if (s->prog) {
            glUseProgram(s->prog);
            glUniform2f(s->uRes, (float)rw, (float)rh);
            glUniform1f(s->uTime, (float)fmod(anim, 10000.0));
            glUniform1f(s->uBeat, (float)fmod(beat, 4096.0));
            glUniform1f(s->uPulse, pulse);
            glUniform1f(s->uDensity, S.value[0]);
            glUniform1f(s->uChaos, S.value[2]);
            glUniform1f(s->uParam, S.value[3]);
            glUniform1f(s->uSeed, S.seed);
            glUniform1f(s->uInvert, (float)S.invert);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        } else { glClearColor(0.3f, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); }

        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, mode.hdisplay, mode.vdisplay);
        glUseProgram(blit);
        glBindTexture(GL_TEXTURE_2D, tex);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        present();

        frames++;
        if (verbose && now - fps_t >= 5.0) {
            fprintf(stderr, "shaderbox: %.1f fps, shader %s, beat %.2f, clock %s\n", frames / (now - fps_t),
                    shader_names[S.shader], beat, S.ext_clock ? "ext" : "free");
            fps_t = now; frames = 0;
        }
    }
    shutdown_display();
    return 0;
}
