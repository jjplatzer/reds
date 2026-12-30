// Offline smoke test of both extension contexts. No browser or signed URL needed.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const vm = require("node:vm");
const read = file => fs.readFileSync(__dirname + "/" + file, "utf8");
const manifest = JSON.parse(read("manifest.json"));
const page = "https://www.liveatc.net/archive.php?m=houston_app#reds=202612202330";
const recording = "https://archive.liveatc.net/test/KIAH2-App-134000-Dec-20-2026-2330Z.mp3";
const saved = [];
let receive;
const worker = vm.createContext({
  URL, importScripts: file => vm.runInContext(read(file), worker),
  chrome: {
    runtime: {onMessage: {addListener: listener => { receive = listener; }}},
    downloads: {download: async request => { saved.push(request); }}
  }
});
vm.runInContext(read(manifest.background.service_worker), worker);

async function test() {
  let click, resultsChanged;
  const time = {options: [{value: "2330Z"}]};
  const facility = {value: "KIAH2-App-134000", selectedOptions: [{defaultSelected: true}]};
  const link = {href: recording};
  const fields = {
    "#archiveDate": {}, "#archiveDateDisplay": {},
    'select[name="time"]': time, 'select[name="facility"]': facility,
    "#archiveResults": {querySelectorAll: () => [link]},
    "#archiveSubmit": {after() {}, addEventListener: (_, fn) => { click = fn; }}
  };
  const tab = vm.createContext({
    URL, location: {href: page},
    document: {querySelector: key => fields[key], createElement: () => ({setAttribute() {}})},
    MutationObserver: class {
      constructor(fn) { resultsChanged = fn; }
      observe() {}
    },
    chrome: {runtime: {sendMessage: message => new Promise(resolve => {
      if (!receive(message, {frameId: 0, url: page}, resolve)) resolve(false);
    })}}
  });
  for (const file of manifest.content_scripts[0].js) vm.runInContext(read(file), tab);
  assert.equal(fields["#archiveDate"].value, "20261220");
  assert.equal(fields["#archiveDateDisplay"].value, "2026-12-20");
  assert.equal(time.value, "2330Z");
  click({isTrusted: false});
  await resultsChanged();
  click({isTrusted: true});
  link.href = recording.replace("2330Z", "2300Z");
  await resultsChanged();
  link.href = recording.replace("archive.liveatc.net", "example.org");
  await resultsChanged();
  assert.equal(saved.length, 0);
  link.href = recording;
  await resultsChanged();
  await resultsChanged();
  assert.equal(saved.length, 1);
  assert.equal(saved[0].filename, "REDS-houston_app-Dec-20-2026-2330Z.mp3");
  assert.equal(saved[0].url, recording);
}
test().catch(error => { console.error(error); process.exitCode = 1; });
