// Shared by the isolated content script and service worker. Never derive a
// local path from a server-provided filename.
function archiveRequest(page) {
  const url = new URL(page);
  const mount = url.searchParams.get("m");
  const match = /^#reds=(\d{4})(\d{2})(\d{2})([01]\d|2[0-3])(00|30)$/.exec(url.hash);
  if (!match || url.origin !== "https://www.liveatc.net" ||
      url.pathname !== "/archive.php" || !mount || !/^[\w-]{1,128}$/.test(mount) ||
      url.searchParams.getAll("m").length !== 1) return;
  const [, year, month, day, hour, minute] = match;
  const dayText = [year, month, day].join("-");
  const utc = new Date(dayText + "T00:00:00Z");
  if (!Number.isFinite(+utc) || utc.toISOString().slice(0, 10) !== dayText) return;
  const slot = hour + minute + "Z";
  const stamp = utc.toLocaleString("en-US", {month: "short", timeZone: "UTC"}) +
      "-" + day + "-" + year + "-" + slot;
  return {mount, stamp, slot, dayText, date: year + month + day};
}

function isRecording(href, receiver, request) {
  try {
    const url = new URL(href);
    return url.origin === "https://archive.liveatc.net" && !url.username && !url.password &&
        decodeURIComponent(url.pathname.split("/").pop()) === receiver + "-" + request.stamp + ".mp3";
  } catch {
    return false;
  }
}
