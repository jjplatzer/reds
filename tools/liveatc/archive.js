// Verification and submission stay in the browser. Do not read the site's
// verification token or submit on the user's behalf.
(() => {
  const request = archiveRequest(location.href);
  if (!request) return;
  const date = document.querySelector("#archiveDate");
  const display = document.querySelector("#archiveDateDisplay");
  const time = document.querySelector('select[name="time"]');
  const facility = document.querySelector('select[name="facility"]');
  const results = document.querySelector("#archiveResults");
  const submit = document.querySelector("#archiveSubmit");
  if (!date || !display || !time || !facility || !results || !submit) return;
  const receiver = facility.value;
  if (!receiver || !facility.selectedOptions[0]?.defaultSelected ||
      !Array.from(time.options).some(option => option.value === request.slot)) return;

  display.value = request.dayText;
  date.value = request.date;
  time.value = request.slot;
  const status = document.createElement("p");
  status.setAttribute("role", "status");
  submit.after(status);
  status.textContent = "REDS · " + receiver + " · " + request.dayText + " " + request.slot +
      " · Verify and click Submit to download.";
  const matches = () => facility.value === receiver && time.value === request.slot &&
      date.value === request.date && display.value === request.dayText;
  let armed = false;
  submit.addEventListener("click", event => {
    armed = event.isTrusted && matches();
    if (!armed) status.textContent = "REDS · Selection changed. Automatic download disabled.";
  });
  const observer = new MutationObserver(async () => {
    if (!armed || !matches()) return;
    for (const link of results.querySelectorAll("a[href]")) {
      if (!isRecording(link.href, receiver, request)) continue;
      armed = false;
      const saved = await chrome.runtime.sendMessage({
        type: "saveRecording", receiver, href: link.href
      }).catch(() => false);
      status.textContent = saved ? "REDS · Download started. Return to REDS and press Shift when ready." :
          "REDS · Download could not start. Save the MP3 manually.";
      return;
    }
  });
  observer.observe(results, {childList: true, subtree: true});
})();
