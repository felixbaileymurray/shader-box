// Truchet tiles, after pjkarlik / David Lublin ISF "Truchet Tile".
// density: tile count | chaos: share of tiles that flip each beat | param: below half = solid triangles, above half = diagonal lines, thicker as it rises
void main(){
  float cells = floor(mix(3.0, 20.0, uDensity));
  vec2 uv = (gl_FragCoord.xy - 0.5*uRes) / uRes.y * cells + vec2(uTime*0.5, uTime*0.2);
  vec2 g = floor(uv), f = fract(uv);
  float beat = floor(uBeat);
  float flip = step(hash12(g + vec2(beat*1.37, uSeed)), uChaos*0.5);
  float o = floor(hash12(g + uSeed + flip*(beat + 1.0)*17.0) * 4.0);
  float d;
  if (o < 0.5) d = f.x - f.y;
  else if (o < 1.5) d = 1.0 - f.y - f.x;
  else if (o < 2.5) d = f.y - f.x;
  else d = f.y - 1.0 + f.x;
  float aa = cells / uRes.y;
  float v = smoothstep(aa, -aa, d);
  if (uParam > 0.5) v = smoothstep(0.0, aa, abs(d) - mix(0.01, 0.2, uParam*2.0 - 1.0));
  gl_FragColor = finish(v);
}
