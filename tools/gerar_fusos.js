// GuardBox - gera main/fusos_dados.h: contornos dos fusos horários da Europa.
// Dados: Natural Earth 1:10m (domínio público), pelo pacote npm world-atlas.
// Uso: npm i world-atlas topojson-client && node tools/gerar_fusos.js main/fusos_dados.h
const fs = require('fs');
const path = require('path');
const req = (m) => require(require.resolve(m, {paths: [process.cwd()]}));
const topo = JSON.parse(fs.readFileSync(require.resolve('world-atlas/countries-10m.json', {paths: [process.cwd()]})));
const {merge} = req('topojson-client');

// fuso (ver config.c) -> países
const ZONAS = {
  0: ['Portugal', 'United Kingdom', 'Ireland', 'Isle of Man', 'Jersey', 'Guernsey', 'Faeroe Is.'],
  1: ['Spain', 'France', 'Andorra', 'Monaco', 'Gibraltar', 'Belgium', 'Netherlands', 'Luxembourg', 'Germany',
      'Switzerland', 'Liechtenstein', 'Austria', 'Italy', 'San Marino', 'Vatican', 'Malta', 'Denmark', 'Norway',
      'Sweden', 'Poland', 'Czechia', 'Slovakia', 'Hungary', 'Slovenia', 'Croatia', 'Bosnia and Herz.', 'Serbia',
      'Montenegro', 'Kosovo', 'Albania', 'Macedonia'],
  2: ['Finland', 'Åland', 'Estonia', 'Latvia', 'Lithuania', 'Ukraine', 'Romania', 'Bulgaria', 'Greece', 'Moldova',
      'Cyprus', 'N. Cyprus'],
  4: ['Turkey', 'Belarus', 'Russia'],   // UTC+3, sem horário de verão
  5: ['Iceland'],                       // UTC+0, sem horário de verão
};
const TOL = 0.004;            // ~400 m
const LON0 = -32, LAT0 = 27;  // canto; passo 0,0015° em longitude e 0,001° em latitude
const PX = 0.0015, PY = 0.001;

// arcos em graus, simplificados (Douglas-Peucker); a fronteira é o mesmo arco dos dois lados
const [sx, sy] = topo.transform.scale, [tx, ty] = topo.transform.translate;
function dp(p) {
  const fica = new Uint8Array(p.length); fica[0] = fica[p.length - 1] = 1;
  const pilha = [[0, p.length - 1]];
  while (pilha.length) {
    const [a, b] = pilha.pop(); let m = -1, md = TOL;
    const k = Math.cos(p[a][1] * Math.PI / 180);
    const dx = (p[b][0] - p[a][0]) * k, dy = p[b][1] - p[a][1], L = Math.hypot(dx, dy);
    for (let i = a + 1; i < b; i++) {
      const ex = (p[i][0] - p[a][0]) * k, ey = p[i][1] - p[a][1];
      const d = L ? Math.abs(ex * dy - ey * dx) / L : Math.hypot(ex, ey);
      if (d > md) { md = d; m = i; }
    }
    if (m > 0) { fica[m] = 1; pilha.push([a, m], [m, b]); }
  }
  return p.filter((_, i) => fica[i]);
}
topo.arcs = topo.arcs.map((arc) => {
  let x = 0, y = 0;
  return dp(arc.map(([a, b]) => { x += a; y += b; return [x * sx + tx, y * sy + ty]; }));
});
delete topo.transform;

const geos = topo.objects.countries.geometries;
const area = (r) => Math.abs(r.reduce((s, p, i) => { const q = r[(i + 1) % r.length]; return s + p[0] * q[1] - q[0] * p[1]; }, 0) / 2);
const poligonos = [];
for (const [z, nomes] of Object.entries(ZONAS)) {
  for (const n of nomes) if (!geos.some((g) => g.properties.name === n)) throw new Error('falta o país ' + n);
  const m = merge(topo, geos.filter((g) => nomes.includes(g.properties.name)));
  for (const pol of m.coordinates) {
    const f = pol[0], lon = f.map((p) => p[0]), lat = f.map((p) => p[1]);
    const cx = (Math.min(...lon) + Math.max(...lon)) / 2, cy = (Math.min(...lat) + Math.max(...lat)) / 2;
    if (area(f) < 0.0005) continue;                                 // ilhéus
    let zona = +z;
    const russia = z === '4' && Math.max(...lon) > 60 && Math.min(...lon) > 0;   // o programa só usa até 45° E
    if (!russia && (cx < -32 || cx > 50 || cy < 27 || cy > 82)) continue;   // ultramar
    if (z === '1' && cy < 30) zona = 0;                              // Canárias: hora de Lisboa
    if (z === '4' && Math.min(...lon) > 45) continue;               // Sibéria: outros fusos
    if (z === '0' && cx < -20) continue;                             // Açores: outro fuso
    if (z === '4' && cx > 19 && cx < 23.5 && cy > 54 && cy < 55.5) zona = 6;   // Kaliningrado: UTC+2 sem verão
    poligonos.push({zona, aneis: pol});
  }
}
const q = (p) => [Math.max(0, Math.min(65535, Math.round((p[0] - LON0) / PX))), Math.max(0, Math.min(65535, Math.round((p[1] - LAT0) / PY)))];
const pts = [], an = [];
for (const {zona, aneis} of poligonos) for (const r of aneis) {
  let u = r.map(q).filter((p, i, a) => !i || p[0] !== a[i - 1][0] || p[1] !== a[i - 1][1]);
  if (u.length > 1 && u[0][0] === u[u.length - 1][0] && u[0][1] === u[u.length - 1][1]) u.pop();
  if (u.length < 3) continue;
  const xs = u.map((p) => p[0]), ys = u.map((p) => p[1]);
  an.push([zona, pts.length, u.length, Math.min(...xs), Math.min(...ys), Math.max(...xs), Math.max(...ys)]);
  pts.push(...u);
}
let o = '// Gerado por tools/gerar_fusos.js - não editar. Contornos: Natural Earth 1:10m (domínio público).\n#pragma once\n#include <stdint.h>\n\n';
o += `#define FUSOS_LON0 (${LON0}.0)\n#define FUSOS_LAT0 (${LAT0}.0)\n#define FUSOS_PX ${PX}\n#define FUSOS_PY ${PY}\n\n`;
o += 'typedef struct { uint8_t fuso; uint32_t ini, n; uint16_t x0, y0, x1, y1; } fuso_anel_t;\n\n';
o += `static const fuso_anel_t FUSOS_ANEIS[${an.length}] = {\n` + an.map((a) => '    {' + a.join(', ') + '},').join('\n') + '\n};\n\n';
o += `static const uint16_t FUSOS_PTS[${pts.length}][2] = {\n`;
for (let i = 0; i < pts.length; i += 10) o += '    ' + pts.slice(i, i + 10).map((p) => `{${p[0]},${p[1]}}`).join(',') + ',\n';
o += '};\n';
fs.writeFileSync(process.argv[2], o);
console.log(an.length, 'contornos,', pts.length, 'pontos,', Math.round(pts.length * 4 / 1024), 'KB');
