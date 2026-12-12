// Static worker for the US WoL disc. All reads stay in the browser.
importScripts("disc.js");
const inputs = {
  "Versions/Base15405/SC2.exe": "fa6e828d3427ddb40e1810bd8108ac4daf8dd1c1a2cd1defd8932f38110dd993",
  "Versions/Shaders14513/baselineCache.bin": "5febc767249f22b3b4da668e26c954544f4d2ad21a6ca99cbfa7ada11b9c08ab"
};
onmessage = async ({data: file}) => {
  try {
    if (!(file instanceof Blob) || file.size !== 7506198528) throw Error("disc-size");
    const m = await Disc({noInitialRun: true});
    m.FS.mkdir("/dvd");
    const data = file.slice(3495936, 3495936 + 7438707184);
    m.FS.mount(m.WORKERFS, {blobs: [{name: "disc.mpqe", data}]}, "/dvd");
    for (const [name, expected] of Object.entries(inputs)) {
      postMessage({type: "reading", name});
      if (m.callMain(["/dvd/disc.mpqe", name, "/tmp/out"])) throw Error("archive");
      const sha = m.UTF8ToString(m._output_sha256());
      if (sha !== expected) throw Error("checksum " + name);
      const bytes = m.FS.readFile("/tmp/out");
      m.FS.unlink("/tmp/out");
      postMessage({type: "input", name, sha, bytes}, [bytes.buffer]);
    }
    postMessage({type: "done"});
  } catch (error) {
    postMessage({type: "error", message: String(error)});
  }
  close();
};
