// Browser equivalent of extraire-shaders.py and build_spv_pack.py's boot-list
// selection. Return views into the verified DVD cache, never copies per shader.
function shaderIndex(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const extraOps = new Set([64,65,66,78,79,80,81,88,90,91,92,93,94,95,96]);
  function length(start) {
    for (let i = start+4; i+4 <= bytes.length && i-start < 262144;) {
      const t = view.getUint32(i, true), op = t & 65535;
      if (t === 65535) return i+4-start;
      if (op === 65534) i += 4 * (1 + ((t >>> 16) & 32767));
      else if (op <= 48 || extraOps.has(op)) i += 4 * (1 + ((t >>> 24) & 15));
      else return 0;
    }
    return 0;
  }
  const entries = new Map();
  for (let i = 0; i+4 <= bytes.length; i++) {
    if (bytes[i] > 1 || (bytes[i+1] !== 2 && bytes[i+1] !== 3) ||
        bytes[i+2] < 254 || bytes[i+3] !== 255) continue;
    const start = i;
    i += 3; // Match Python's non-overlapping version tokens.
    const n = length(start);
    if (!n) continue;
    const code = bytes.subarray(start, start+n);
    let hash = 0xcbf29ce484222325n;
    for (const b of code) hash = BigInt.asUintN(64, (hash ^ BigInt(b)) * 0x100000001b3n);
    const key = hash.toString(16).padStart(16, "0");
    const pixel = code[2] === 255;
    if (!pixel && (key === "06b1fbd215286417" || key === "142e67baf6da1eaa")) continue;
    if (!entries.has(key)) entries.set(key, {key, pixel, code});
  }
  // These fixed-function UI stages are synthesized by the translator.
  for (const key of ["fe1eb3817fe96add","d22b23e991b089a2","f8715a957d2dd418"]) {
    if (!entries.has(key)) entries.set(key, {key, pixel:key !== "f8715a957d2dd418", code:null});
  }
  return Array.from(entries.keys()).sort().map(key => entries.get(key));
}
