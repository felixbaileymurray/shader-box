// TurbulentShapes, after Joseph Fiola (SaturdayShader wk 28), Patricio Gonzalez Vivo and @kyndinfo.
// density: grid size | chaos: noise spin + scale spread | param: base shape (rect, line, tri, square, hex, circle, ring, thick ring)
#define PI 3.14159265
vec3 mod289(vec3 x){ return x - floor(x*(1.0/289.0))*289.0; }
vec2 mod289(vec2 x){ return x - floor(x*(1.0/289.0))*289.0; }
vec3 permute(vec3 x){ return mod289(((x*34.0)+1.0)*x); }
float snoise(vec2 v){
  const vec4 C = vec4(0.211324865405187, 0.366025403784439, -0.577350269189626, 0.024390243902439);
  vec2 i = floor(v + dot(v, C.yy));
  vec2 x0 = v - i + dot(i, C.xx);
  vec2 i1 = (x0.x > x0.y) ? vec2(1.0,0.0) : vec2(0.0,1.0);
  vec4 x12 = x0.xyxy + C.xxzz; x12.xy -= i1;
  i = mod289(i);
  vec3 p = permute(permute(i.y + vec3(0.0,i1.y,1.0)) + i.x + vec3(0.0,i1.x,1.0));
  vec3 m = max(0.5 - vec3(dot(x0,x0), dot(x12.xy,x12.xy), dot(x12.zw,x12.zw)), 0.0);
  m = m*m; m = m*m;
  vec3 x = 2.0*fract(p*C.www) - 1.0;
  vec3 h = abs(x) - 0.5;
  vec3 ox = floor(x + 0.5);
  vec3 a0 = x - ox;
  m *= 1.79284291400159 - 0.85373472095314*(a0*a0 + h*h);
  vec3 g; g.x = a0.x*x0.x + h.x*x0.y; g.yz = a0.yz*x12.xz + h.yz*x12.yw;
  return 130.0*dot(m, g);
}
float polygon(vec2 p, float n, float size){
  float a = atan(p.x, p.y) + 0.2;
  float b = 6.28319 / n;
  return cos(floor(0.5 + a/b)*b - a)*length(p) - size;
}
float shapeSDF(vec2 p, float i, float s){
  if (i < 0.5) return polygon(p, 2.0, s);
  if (i < 1.5) return polygon(p, 1.0, s);
  if (i < 2.5) return polygon(p, 3.0, s);
  if (i < 3.5) return polygon(p, 4.0, s);
  if (i < 4.5) return polygon(p, 6.0, s);
  if (i < 5.5) return length(p) - s;
  if (i < 6.5) return abs(length(p) - s) - s*0.25;
  return abs(length(p) - s*2.0) - s;
}
mat2 rot(float a){ float c = cos(a), s = sin(a); return mat2(c,-s,s,c); }
void main(){
  float zoom = mix(4.0, 28.0, uDensity);
  vec2 st = (gl_FragCoord.xy - 0.5*uRes) / uRes.y * zoom + 0.5;
  vec2 ip = floor(st), fp = fract(st) - 0.5;
  float n = snoise(ip*mix(0.05, 0.35, uChaos) + vec2(uTime*0.6, uSeed));
  fp = rot(n*mix(0.2, 3.0, uChaos)*PI) * fp;
  float s = clamp(n*0.5 + 0.5, 0.0, 1.0) * mix(0.22, 0.36, uChaos) * (1.0 + 0.25*uPulse);
  float t = mod(uParam*7.99 + uTime*0.05*uChaos, 8.0);
  float i0 = floor(t), i1 = mod(i0 + 1.0, 8.0);
  float f = smoothstep(0.8, 1.0, fract(t));
  float d = mix(shapeSDF(fp, i0, s), shapeSDF(fp, i1, s), f);
  float aa = zoom / uRes.y;
  gl_FragColor = finish(1.0 - smoothstep(-aa, aa, d));
}
