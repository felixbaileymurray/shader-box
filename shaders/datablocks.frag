// DataBlocks, after AxiomCrux Pattern_DataBlocks_03 and Book of Shaders "ikeda-03".
// density: rows + fill | chaos: per-row speed spread + glitch reseeds on beats | param: RGB split width
float bars(vec2 st, float rows, float fill, float xoff){
  float row = floor(st.y*rows);
  float rs = hash12(vec2(row, uSeed));
  float dir = rs < 0.5 ? -1.0 : 1.0;
  float spd = mix(1.0, 0.2 + 1.8*hash12(vec2(row, uSeed + 7.0)), uChaos);
  float cols = rows * 1.2;
  float x = st.x*cols + xoff + dir*spd*mod(uTime*8.0, 997.0);
  float glitch = step(1.0 - 0.6*uChaos, hash12(vec2(row, floor(uBeat))));
  float rowFill = clamp(fill + (hash12(vec2(row, uSeed + 3.0)) - 0.5)*0.6, 0.05, 0.95);
  float on = step(rowFill, hash12(vec2(floor(x), row + uSeed*13.0 + glitch*floor(uBeat))));
  return on * step(0.22, fract(st.y*rows));
}
void main(){
  vec2 st = gl_FragCoord.xy / uRes.y;
  float rows = floor(mix(10.0, 48.0, uDensity));
  float fill = mix(0.7, 0.35, uDensity);
  float split = (uParam*0.03 + uPulse*0.01) * step(0.02, uParam + uPulse);
  vec3 c = vec3(bars(st, rows, fill, -split), bars(st, rows, fill, 0.0), bars(st, rows, fill, split));
  gl_FragColor = finish3(c);
}
