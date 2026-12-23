// Only handle a REDS request on the normal archive form. Verification and
// submission stay in the browser. No cookies or tokens are read or stored.
(() => {
  const match = /^#reds=(\d{4})(\d{2})(\d{2})([01]\d|2[0-3])(00|30)$/.exec(location.hash);
  if (!match || location.pathname !== "/archive.php") return;
  const [, year, month, day, hour, minute] = match;
  const date = document.querySelector("#archiveDate");
  const display = document.querySelector("#archiveDateDisplay");
  const time = document.querySelector('select[name="time"]');
  const facility = document.querySelector('select[name="facility"]');
  const results = document.querySelector("#archiveResults");
  const submit = document.querySelector("#archiveSubmit");
  if (!date || !display || !time || !facility || !results || !submit) return;
  const slot = hour + minute + "Z";
  const receiver = facility.value;
  if (!receiver || !facility.selectedOptions[0]?.defaultSelected ||
      !Array.from(time.options).some(option => option.value === slot)) return;

  const dayText = [year, month, day].join("-");
  const utc = new Date(dayText + "T00:00:00Z");
  if (!Number.isFinite(+utc) || utc.toISOString().slice(0, 10) !== dayText) return;
  display.value = dayText;
  date.value = year + month + day;
  time.value = slot;
  const stamp = utc.toLocaleString("en-US", {month: "short", timeZone: "UTC"}) +
      "-" + day + "-" + year + "-" + slot;
  const filename = receiver + "-" + stamp + ".mp3";
  // Never follow a different feed or slot if the user edits the form.
  const matches = () => facility.value === receiver && time.value === slot &&
      date.value === year + month + day && display.value === dayText;
  let armed = false;
  submit.addEventListener("click", event => { armed = event.isTrusted && matches(); });
  const observer = new MutationObserver(() => {
    if (!armed || !matches()) return;
    for (const link of results.querySelectorAll("a[href]")) {
      const url = new URL(link.href);
      if (url.origin !== "https://archive.liveatc.net" ||
          url.pathname.split("/").pop() !== encodeURIComponent(filename)) continue;
      observer.disconnect();
      armed = false;
      link.click();
      return;
    }
  });
  observer.observe(results, {childList: true, subtree: true});
})();
