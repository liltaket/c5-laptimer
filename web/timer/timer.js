// How the timer looks where it is paired: a picture of it at rest, one of its light alone, which gets its colour in the
// page, and the picture on the timer's own shape for as long as it turns. All in this folder, and nothing else has to
// know: the page draws a plain one of its own where this does not come (web/index.html, timerPicture).
//
// The folder is served under a name made from what is in it (firmware/tools/page_files.py), so a browser can keep it for
// good. The page has that name: the build stops, and says what it is now, when something here changed.
const at = f => new URL(f, import.meta.url).href;
const RATIO = 1000 / 1054.92, OUT = [4, 27, 17, 12], BOX = [.00635, .0528, 1.06366, .97677];   // the timer itself in the picture; how far the picture goes outside it (its shadow), in %; and where the picture is in the camera's frame
const decoded = async src => { const i = new Image(); i.src = src; await i.decode(); return i; };
const CSS = `
.tim.real{--r:${RATIO}} .tim.real > *{display:block} .real > .off,.real > .lit,.real > .hot{inset:${OUT.map(v => `${-v}%`).join(" ")};width:auto;height:auto} .real > .off{width:${100 + OUT[1] + OUT[3]}%;height:${100 + OUT[0] + OUT[2]}%}
.off{transition:filter .6s var(--ease)} .stage.busy .off{animation:find .8s ease-in-out infinite alternate} .stage.keyed .off,.plate .off{filter:brightness(.36)} .stage.stopped .off{filter:brightness(.4)} .lent .off{filter:none!important}
.real > .lit,.hot{background:currentColor;--l:url(${at("light.avif")});-webkit-mask:var(--l) 0 0/100% 100%;mask:var(--l) 0 0/100% 100%} .real > .hot{background:color-mix(in srgb,currentColor 90%,#fff);-webkit-mask-image:var(--l),var(--l),var(--l),var(--l);mask-image:var(--l),var(--l),var(--l),var(--l);-webkit-mask-composite:source-in;mask-composite:intersect}
.hot{opacity:0;transition:opacity .24s ease-in} .on .hot{transition:opacity .17s ease-out;opacity:1} .plate .hot{opacity:1} .lent .hot{opacity:0!important} .mine .hot{transition-duration:.6s!important} .turning > :not(.gl,.haze){visibility:hidden}
@media (prefers-reduced-motion:reduce){.hot{transition:opacity .22s linear!important} .stage.busy .off{animation-duration:2.4s}}`;
// calm: true when nothing is to move. mark: the logo, as an SVG image's source. -> {html, comes(el), shows(el)}
export async function picture({calm, mark}) {
  const all = await Promise.all([decoded(at("off.avif")), decoded(at("light.avif")), decoded(mark)]);
  document.head.append(Object.assign(document.createElement("style"), {textContent: CSS}));
  return {
    html: `<div class="tim real"><i class="haze"></i><img class="off" src="${at("off.avif")}" alt="" decoding="sync"><i class="lit"></i><i class="hot"></i></div>`,
    // Out of the dark, round to its place, and a light passes.
    comes: el => calm() || turn(el, all, 1500, t => ({deg: 15 * (1 - slow(t)), dim: .12 + .88 * smooth(clip(t * 1.7)), sheen: .05 + 1.05 * ease(clip(t * 1.02))})),
    // It shows itself once, lit, and as the lock closes a light passes over the lid and the engraving.
    shows: el => calm() || turn(el, all, 2600, t => ({deg: -8 * (t < .32 ? smooth(t / .32) : 1 - smooth(clip((t - .32) / .68))), lit: 1, dim: .36, sheen: ease(clip((t - .28) / .7)) * 1.1})),
  };
}
const smooth = t => t * t * t * (t * (6 * t - 15) + 10), ease = t => t * t * (3 - 2 * t), slow = t => 1 - (1 - t) ** 3.4, clip = t => Math.min(1, Math.max(0, t));
async function turn(tim, [off, light, mark], ms, step) {   // step: from 0..1 of the time to what turner draws; the last is the picture as it stands
  const cv = document.createElement("canvas"); cv.className = "gl"; tim.append(cv);
  // The picture and the canvas on whole pixels, which no browser rounds: else the timer moves by a part of one when it comes to rest. Without transforms: it may be on its way.
  const all = tim.parentElement.getBoundingClientRect(), css = getComputedStyle(tim), [t, r, b, l] = OUT.map(v => v / 100), [u, v, w, h] = BOX, on = Math.round;
  const side = (from, room, size, before, after, at, len) => { const a = from + (room - size) / 2, i = on(a - before * size), n = on(a + size * (1 + after)) - i, c = on(a - .3 * size), m = on(a + 1.3 * size) - c, of = v => `${v / size * 100}%`; return {pic: [of(i - a), of(n)], cv: [of(c - a), of(m)], px: m, mid: at + (c + m / 2 - i) / n * len, view: m / n * len}; };
  const X = side(all.x, all.width, parseFloat(css.width), l, r, u, w), Y = side(all.y, all.height, parseFloat(css.height), t, b, v, h);
  const lay = (e, k) => Object.assign(e.style, {inset: "auto", left: X[k][0], width: X[k][1], top: Y[k][0], height: Y[k][1]}); lay(cv, "cv"); tim.querySelectorAll(".off,.lit,.hot").forEach(e => lay(e, "pic"));
  const k = Math.min(2, devicePixelRatio || 1); cv.width = on(X.px * k); cv.height = on(Y.px * k);
  let draw = null; try { draw = turner(cv, {off, light, mark, view: [X.mid, Y.mid, X.view, Y.view]}); } catch (e) { console.warn(e); } if (!draw) return cv.remove();
  draw(step(0)); tim.classList.add("turning"); const t0 = performance.now();
  await new Promise(done => { (function next() { if (!tim.isConnected) return done(); const t = clip((performance.now() - t0) / ms); draw(step(t)); t < 1 ? requestAnimationFrame(next) : done(); })(); });
  tim.classList.remove("turning"); cv.remove(); draw.end();   // at once: they are the same, and one faded over the other would show two shadows
}

// ---------- the timer as a shape with its picture on it. In mm; the camera is the one the picture was taken with ----------
const RAD = Math.PI / 180, H = 37, CASE = "M-47 -45V45A7 7 0 0 0 -40 52H12.830A7 7 0 0 0 17.780 49.950L44.950 22.780A7 7 0 0 0 47 17.830V-45A7 7 0 0 0 40 -52H-40A7 7 0 0 0 -47 -45Z";   // the case from above, y towards the viewer
// sheen: a long soft light that passes over, broad on the frosted lid, and a narrow one that sweeps over the engraving: a reflection, at most half as bright as white.
// turner(canvas, {off, light, mark: decoded images, view: middle and size of what the canvas shows}) -> draw({deg, lit: 0..1, sheen: 0..1 or -1, dim}), or null without WebGL
function turner(cv, o) {
  const gl = cv.getContext("webgl", {alpha: true, premultipliedAlpha: true, antialias: true}); if (!gl) return null;
  // the camera
  const el = 56 * RAD, az = 4 * RAD, F = 122 / 36, D = 460, aim = [0, -2, 17], dir = [Math.sin(az) * Math.cos(el), -Math.cos(az) * Math.cos(el), Math.sin(el)], right = [Math.cos(az), Math.sin(az), 0], up = [-Math.sin(az) * Math.sin(el), Math.cos(az) * Math.sin(el), Math.cos(el)];
  // the case's outline, and a strip for its sides
  const p = document.createElementNS("http://www.w3.org/2000/svg", "path"); p.setAttribute("d", CASE); const len = p.getTotalLength(), N = 220, P = [...Array(N)].map((_, i) => { const q = p.getPointAtLength(len * i / N); return [q.x, -q.y]; });
  const V = []; const tri = (a, b, c, n) => { for (const q of [a, b, c]) V.push(...q, ...n); }, quad = (a, b, c, d, n) => { tri(a, b, c, n); tri(a, c, d, n); };
  const area = P.reduce((s, a, i) => { const b = P[(i + 1) % N]; return s + a[0] * b[1] - b[0] * a[1]; }, 0) > 0 ? 1 : -1;
  P.forEach((a, i) => { const b = P[(i + 1) % N], n = [(b[1] - a[1]) * area, (a[0] - b[0]) * area, 0], l = Math.hypot(...n); n[0] /= l; n[1] /= l; quad([...a, 0], [...b, 0], [...b, H], [...a, H], n); });
  const side = V.length / 6; P.forEach((a, i) => tri([0, 0, H], [...a, H], [...P[(i + 1) % N], H], [0, 0, 1])); const top = V.length / 6;
  const s = Math.SQRT1_2, c = [32.2, -35.6, 18.2], n = [s, -s, 0], t = [s, s, 0], at = (u, v, w) => [0, 1, 2].map(k => c[k] + t[k] * u + n[k] * w + (k === 2 ? v : 0)), W = 13, Z = 15.5, Q = 2.6;   // the connector: a plate on the cut corner, and its ring
  quad(at(-W, -Z, Q), at(W, -Z, Q), at(W, Z, Q), at(-W, Z, Q), n); quad(at(-W, Z, 0), at(W, Z, 0), at(W, Z, Q), at(-W, Z, Q), [0, 0, 1]); quad(at(-W, -Z, 0), at(-W, Z, 0), at(-W, Z, Q), at(-W, -Z, Q), t.map(x => -x)); quad(at(W, -Z, 0), at(W, Z, 0), at(W, Z, Q), at(W, -Z, Q), t);
  for (let i = 0; i < 40; i++) { const [a, b] = [i, i + 1].map(j => [12.2 * Math.cos(j * Math.PI / 20), 12.2 * Math.sin(j * Math.PI / 20)]), m = [0, 1, 2].map(k => t[k] * a[0] / 12.2 + (k === 2 ? a[1] / 12.2 : 0)); quad(at(...a, Q), at(...b, Q), at(...b, 5.3), at(...a, 5.3), m); tri(at(0, 0, 5.3), at(...a, 5.3), at(...b, 5.3), n); }
  const con = V.length / 6; quad([-130, -130, 0], [130, -130, 0], [130, 130, 0], [-130, 130, 0], [0, 0, 1]); const all = V.length / 6;
  const v3 = a => `vec3(${a.map(x => x.toFixed(5)).join()})`;
  const COMMON = `precision highp float; const vec3 R=${v3(right)},U=${v3(up)},E=${v3(dir)},A=${v3(aim)}; vec3 cam(vec3 p){vec3 d=p-A;return vec3(dot(d,R)*${F.toFixed(5)},dot(d,U)*${F.toFixed(5)},${D.toFixed(1)}-dot(d,E));}`;
  const make = (type, src) => { const x = gl.createShader(type); gl.shaderSource(x, src); gl.compileShader(x); if (!gl.getShaderParameter(x, gl.COMPILE_STATUS)) throw gl.getShaderInfoLog(x); return x; };
  const g = gl.createProgram(); gl.attachShader(g, make(gl.VERTEX_SHADER, `${COMMON} attribute vec3 p,n; uniform vec2 cs; uniform vec4 view; varying vec3 P,M,W; vec3 rot(vec3 v){return vec3(v.x*cs.x-v.y*cs.y,v.x*cs.y+v.y*cs.x,v.z);}
    void main(){P=p;M=n;vec3 a=vec3(0.,-2.,0.);W=rot(p-a)+a;vec3 q=cam(W);gl_Position=vec4((q.x+q.z*view.x)*view.z,(q.y+q.z*view.y)*view.w,(q.z-460.)*.005*q.z,q.z);}`));
  gl.attachShader(g, make(gl.FRAGMENT_SHADER, `${COMMON} varying vec3 P,M,W; uniform sampler2D off,light,mark,shade; uniform vec4 box; uniform vec2 cs; uniform float lit,sheen,dim,part;
    vec2 uv(vec3 p){vec3 q=cam(p);vec2 s=vec2(.5+q.x/q.z,.5-q.y/q.z);return (s-box.xy)/box.zw;}
    void main(){
      if(part>2.5){float a=texture2D(shade,P.xy/260.+.5).a;gl_FragColor=vec4(0.,0.,0.,a);return;}
      vec3 V=normalize(A+E*${D.toFixed(1)}-P); float seen=dot(M,V); vec2 t=uv(P); vec4 c=texture2D(off,t); float solid=part>1.5?smoothstep(.62,.98,c.a)*step(.02,seen):1.; if(solid<.02)discard; vec3 k=c.a>.02?c.rgb/c.a:vec3(.3);
      vec3 N=vec3(M.x*cs.x-M.y*cs.y,M.x*cs.y+M.y*cs.x,M.z);
      if(part<.5){float was=.5+.5*M.y,now=.5+.5*N.y; k=mix(vec3(mix(.34,.46,1.-now)),k*(1.+.5*(was-now)),smoothstep(.0,.16,seen));}
      k*=dim;
      float l=part<1.5&&part>.5||part<.5&&seen>.05?texture2D(light,t).a*lit:0.; k=mix(mix(k,vec3(1.),l),vec3(1.),l*l*l*l);
      if(sheen>-.5){
        vec2 d=normalize(vec2(.88,-.47)); float x=dot(W.xy,d)-mix(-125.,125.,sheen); float band=exp(-x*x/(2.*26.*26.)),thin=exp(-x*x/(2.*8.*8.));
        if(part>.5&&part<1.5){vec2 e=vec2(P.y+19.,P.x-16.5)/28.; vec2 m=vec2(.5+e.x,.5+e.y); vec4 z=texture2D(mark,m); vec2 q=(z.rg-.5)*2.; vec2 w=vec2(q.y,q.x); w=vec2(w.x*cs.x-w.y*cs.y,w.x*cs.y+w.y*cs.x);
          float edge=dot(w,-d); k+=band*.10-vec3(band*max(-edge,0.)*.10); k=mix(k,max(k*1.25,vec3(.5)),min(thin*max(edge,0.)*1.3,1.)); }
        else k+=thin*.05*max(N.x,0.); }
      gl_FragColor=vec4(k,1.)*solid;}`)); gl.linkProgram(g); if (!gl.getProgramParameter(g, gl.LINK_STATUS)) throw gl.getProgramInfoLog(g); gl.useProgram(g);
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer()); gl.bufferData(gl.ARRAY_BUFFER, new Float32Array(V), gl.STATIC_DRAW); ["p", "n"].forEach((k, i) => { const a = gl.getAttribLocation(g, k); gl.enableVertexAttribArray(a); gl.vertexAttribPointer(a, 3, gl.FLOAT, false, 24, i * 12); });
  const u = k => gl.getUniformLocation(g, k); let unit = 0;
  const tex = (name, src, pre) => { gl.activeTexture(gl.TEXTURE0 + unit); gl.bindTexture(gl.TEXTURE_2D, gl.createTexture()); gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, pre); gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, gl.RGBA, gl.UNSIGNED_BYTE, src); for (const [k, v] of [[gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE], [gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE], [gl.TEXTURE_MIN_FILTER, gl.LINEAR]]) gl.texParameteri(gl.TEXTURE_2D, k, v); gl.uniform1i(u(name), unit++); };
  tex("off", o.off, true); tex("light", o.light, true);
  // the ground's shadow, from the outline, the same as the picture has at rest
  const sh = Object.assign(document.createElement("canvas"), {width: 256, height: 256}), x = sh.getContext("2d"), k = 256 / 260, path = new Path2D(CASE);
  x.setTransform(k, 0, 0, k, -600, 128); x.shadowColor = "rgb(0 0 0/.36)"; x.shadowBlur = 14 * k; x.shadowOffsetX = 728 + 7 * k; x.shadowOffsetY = k; x.fill(path);   // a shadow's own blur: a canvas filter is missing in Safari
  gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, true); tex("shade", sh, true); gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false);
  // which way the engraving's walls face, from the mark itself
  const S = 256, mk = Object.assign(document.createElement("canvas"), {width: S, height: S}), m = mk.getContext("2d", {willReadFrequently: true}); m.drawImage(o.mark, 0, 0, S, S);
  const a = m.getImageData(0, 0, S, S).data, out = m.createImageData(S, S); for (let y = 0; y < S; y++) for (let i = 0; i < S; i++) { const h = (i, y) => a[(Math.min(S - 1, Math.max(0, y)) * S + Math.min(S - 1, Math.max(0, i))) * 4 + 3], q = (y * S + i) * 4; out.data[q] = 127.5 + (h(i + 1, y) - h(i - 1, y) + h(i + 2, y) - h(i - 2, y)) * .3; out.data[q + 1] = 127.5 + (h(i, y + 1) - h(i, y - 1) + h(i, y + 2) - h(i, y - 2)) * .3; out.data[q + 3] = 255; }
  tex("mark", out, false);
  gl.uniform4f(u("box"), ...BOX); gl.enable(gl.BLEND); gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA); gl.enable(gl.DEPTH_TEST); gl.depthFunc(gl.LEQUAL); gl.clearColor(0, 0, 0, 0);
  const [vx, vy, vw, vh] = o.view;   // the part of the picture's plane that the canvas shows: middle and size, 0..1
  const draw = ({deg = 0, lit = 0, sheen = -1, dim = 1}) => {
    gl.viewport(0, 0, cv.width, cv.height); gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT); gl.uniform4f(u("view"), .5 - vx, vy - .5, 2 / vw, 2 / vh); gl.uniform2f(u("cs"), Math.cos(deg * RAD), Math.sin(deg * RAD));
    gl.uniform1f(u("lit"), lit); gl.uniform1f(u("sheen"), sheen); gl.uniform1f(u("dim"), dim);
    gl.depthMask(false); gl.uniform1f(u("part"), 3); gl.drawArrays(gl.TRIANGLES, con, all - con); gl.depthMask(true); [[0, 0, side], [1, side, top], [2, top, con]].forEach(([k, a, b]) => { gl.uniform1f(u("part"), k); gl.drawArrays(gl.TRIANGLES, a, b - a); });
  };
  draw.end = () => gl.getExtension("WEBGL_lose_context")?.loseContext(); return draw;
}
