// Private build only. The disc stays on the PC. The PS4 supplies three local files.
Object.assign(I18N.sv, {
  zeroBanner:"Privat test · Kampanj och co-op. PS4 kontrollerar varje fil och hoppar över de som redan är klara.",
  discTitle:"Wings of Liberty · USA-DVD (enUS 1.0)",
  discHint:"Välj din ISO på datorn. Låt fliken vara öppen medan Firefox bygger filerna. Det kan ta en stund.",
  discPick:"Välj ISO och installera", waiting:"Väntar på ISO…", step1:"1. ISO", step3:"3. Installation"
});
Object.assign(I18N.en, {
  zeroBanner:"Private test · Campaign and co-op. PS4 checks every file and skips completed files.",
  discTitle:"Wings of Liberty · US DVD (enUS 1.0)",
  discHint:"Choose your ISO on this computer. Keep this tab open while Firefox builds the files. This may take a while.",
  discPick:"Choose ISO and install", waiting:"Waiting for ISO…", step1:"1. ISO", step3:"3. Installation"
});
el("dropzone").style.display = el("btnDeploy").style.display = "none";
el("btnCancel").onclick = () => currentRequest?.abort();
el("pickDisc").onclick = () => el("discFile").click();
el("discFile").onchange = async event => {
  const file = event.target.files[0];
  event.target.value = "";
  if (!file || busy || complete || !inventory) return;
  busy = true;
  controls();
  currentRequest = new AbortController();
  const {signal} = currentRequest;
  const status = el("discStatus"), current = el("curFile");
  const names = Object.keys(inventory);
  const total = names.reduce((sum,n) => sum + inventory[n].size, 0);
  let worker, done = 0, count = 0, skipped = 0, start;
  function update(partial = 0) {
    const pct = Math.min(100, 100 * (done + partial) / total).toFixed(1) + "%";
    el("progFill").style.width = el("pctText").textContent = pct;
    el("stFiles").textContent = count + " / " + names.length;
    el("stSkip").textContent = skipped;
    el("stSpeed").textContent = partial ?
      (partial / Math.max(1, performance.now()-start) / 1000).toFixed(1) + " MB/s" : "—";
  }
  function verified(name) {
    done += inventory[name].size;
    ++count;
    update();
    addLog("✓ " + name);
  }
  setStep(2);
  update();
  try {
    if (file.size !== 7506198528) throw Error("disc-size");
    status.textContent = tr("Kontrollerar filer på PS4", "Checking files on PS4");
    const tasks = [], copies = [];
    for (const name of names) {
      current.textContent = "SHA-256 · " + name;
      if ((await request("/has?path="+encodeURIComponent(name), {signal})).has) {
        ++skipped;
        verified(name);
      } else if (inventory[name].source === "disc") tasks.push({name, size:inventory[name].size});
      else copies.push(name);
    }
    status.textContent = tr("Kontrollerar skivan", "Checking disc");
    current.textContent = "SHA-256 · ISO";
    await new Promise((resolve, reject) => {
      worker = new Worker("/build/install-disc.js");
      signal.addEventListener("abort", () => reject(Error("cancel")), {once:true});
      worker.onerror = e => reject(Error(e.message));
      worker.onmessage = ({data:d}) => {
        switch (d.type) {
          case "hash": current.textContent = "SHA-256 · ISO · " + d.mib + " / 7095 MiB"; break;
          case "reading":
            setStep(3);
            status.textContent = tr("Bygger från skivan", "Building from disc");
            current.textContent = d.name;
            start = performance.now();
            break;
          case "log": current.textContent = d.line; break;
          case "progress": update(d.bytes); break;
          case "verified": verified(d.name); break;
          case "error": reject(Error(d.message)); break;
          case "done": resolve(); break;
        }
      };
      worker.postMessage({file, tasks});
    });
    setStep(3);
    status.textContent = tr("Kopierar lokalt på PS4", "Copying locally on PS4");
    for (const name of copies) {
      current.textContent = name;
      await request("/copy?path="+encodeURIComponent(name), {method:"POST", signal});
      verified(name);
    }
    if (!(await request("/finish", {method:"POST", signal})).done) throw Error("Incomplete");
    complete = true;
    setStep(4);
    current.textContent = tr("Verifierat på PS4", "Verified on PS4");
    status.textContent = tr("Stäng EutherPort. Installera följande paket i GoldHEN Package Installer.",
                            "Close EutherPort. Install this package in GoldHEN Package Installer.") +
                         " StarCraft2-PS4-Local-MenuFix.pkg";
  } catch (e) {
    const message = signal.aborted ? tr("Avbrutet", "Cancelled") :
      /disc-size|disc-checksum/.test(e.message) ?
        tr("Fel skivavbild. Använd USA-DVD:n (enUS 1.0).", "Wrong image. Use the US DVD (enUS 1.0).") : e.message;
    addLog(current.textContent + " · " + message);
    status.textContent = message + tr(" Välj ISO igen för att fortsätta.", " Choose the ISO again to resume.");
    setStep(1);
  } finally {
    worker?.terminate();
    busy = false;
    controls();
  }
};
