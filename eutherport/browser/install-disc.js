// Runs in a dedicated worker. Synchronous requests apply backpressure to StormLib.
importScripts("disc.js");
const BLOCK = 4 * 1024 * 1024;
function send(path, bytes) {
  const xhr = new XMLHttpRequest();
  xhr.open("POST", path, false);
  xhr.setRequestHeader("Content-Type", "application/octet-stream");
  xhr.send(bytes);
  if (xhr.status !== 200) throw Error("HTTP " + xhr.status + " " + xhr.responseText);
}

// The MPQ header and the current file's sector table can be backpatched.
// Retain block zero and a window larger than the DVD's largest entry (126 MB).
// Everything else goes straight to the receiver's uncommitted .part file.
function output(m, name, size) {
  const query = "?path=" + encodeURIComponent(name);
  const blocks = new Map();
  let next = BLOCK;
  m.FS.writeFile("/tmp/out", new Uint8Array(0));
  const node = m.FS.lookupPath("/tmp/out").node;
  const ops = node.node_ops;
  node.node_ops = {...ops, setattr(n, attr) {
    if (attr.size !== undefined) {
      if (attr.size > size || attr.size < next - BLOCK) throw Error("resize " + attr.size);
      n.usedBytes = attr.size;
      attr = {...attr};
      delete attr.size;
    }
    ops.setattr(n, attr);
  }};
  function flush() {
    const bytes = blocks.get(next);
    if (!bytes) throw Error("missing block " + next);
    const n = Math.min(BLOCK, size - next);
    send("/block" + query + "&at=" + next, bytes.subarray(0, n));
    blocks.delete(next);
    next += n;
    postMessage({type:"progress", name, bytes:next - BLOCK});
  }
  function access(buffer, offset, length, pos, writing) {
    if (!writing) length = Math.max(0, Math.min(length, node.usedBytes - pos));
    if (pos < 0 || pos + length > size) throw Error("range " + pos + " + " + length);
    for (let done = 0; done < length;) {
      const start = pos - pos % BLOCK;
      const n = Math.min(length - done, BLOCK - (pos - start));
      if (start && start < next) throw Error("late seek " + pos);
      if (!blocks.has(start)) blocks.set(start, new Uint8Array(BLOCK));
      const data = blocks.get(start);
      if (writing) data.set(buffer.subarray(offset, offset+n), pos-start);
      else buffer.set(data.subarray(pos-start, pos-start+n), offset);
      done += n;
      pos += n;
      offset += n;
    }
    if (writing) {
      node.usedBytes = Math.max(node.usedBytes, pos);
      while (next + 34 * BLOCK <= node.usedBytes) flush();
    }
    return length;
  }
  node.stream_ops = {...node.stream_ops,
    read: (s, b, o, l, p) => access(b, o, l, p, false),
    write: (s, b, o, l, p) => access(b, o, l, p, true)
  };
  return () => {
    if (node.usedBytes !== size) throw Error("size " + node.usedBytes + "/" + size);
    while (next < size) flush();
    send((size <= BLOCK ? "/upload/file" : "/block") + query +
         (size <= BLOCK ? "" : "&at=0"), blocks.get(0).subarray(0, Math.min(size, BLOCK)));
    m.FS.unlink("/tmp/out");
    blocks.clear();
  };
}

onmessage = async ({data:{file, tasks}}) => {
  try {
    if (!(file instanceof Blob) || file.size !== 7506198528) throw Error("disc-size");
    const m = await Disc({noInitialRun:true, print:line => postMessage({type:"log",line})});
    m.FS.mkdir("/dvd");
    const data = file.slice(3495936, 3495936 + 7438707184);
    m.FS.mount(m.WORKERFS, {blobs:[{name:"disc.mpqe",data}]}, "/dvd");
    const sha = m.UTF8ToString(m._disc_sha256());
    if (sha !== "5656ba6c1497fd911e392e9dc2a0358dc63ccb4907e73e4ff100048721eceeec")
      throw Error("disc-checksum");
    // Amortize FileReaderSync calls across adjacent sectors.
    const dvd = m.FS.lookupPath("/dvd/disc.mpqe").node;
    const reader = new FileReaderSync();
    let base = 0, page = new Uint8Array();
    dvd.stream_ops = {...dvd.stream_ops, read(s, b, o, l, pos) {
      if (pos >= data.size || !l) return 0;
      if (pos < base || pos + l > base + page.length) {
        base = pos;
        page = new Uint8Array(reader.readAsArrayBuffer(data.slice(pos, pos + Math.max(l, 131072))));
      }
      const bytes = page.subarray(pos-base, pos-base+l);
      b.set(bytes, o);
      return bytes.length;
    }};
    for (const {name,size} of tasks) {
      postMessage({type:"reading", name});
      const finish = output(m, name, size);
      if (m.callMain(["/dvd/disc.mpqe", name.slice(4), "/tmp/out"])) throw Error("archive " + name);
      if (name.endsWith(".SC2Assets")) m._patch_output();
      finish();
      postMessage({type:"verified", name});
    }
    postMessage({type:"done"});
  } catch (e) {
    postMessage({type:"error", message:String(e)});
  }
  close();
};
