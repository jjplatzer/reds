importScripts("request.js");

// Chrome may play an MP3 in the tab when following a link. Explicitly save
// just this verified result under the REDS mount, even for archive aliases.
chrome.runtime.onMessage.addListener((message, sender, reply) => {
  if (sender.frameId !== 0 || !sender.url || message?.type !== "saveRecording") return;
  const request = archiveRequest(sender.url);
  if (!request || !message.receiver || !isRecording(message.href, message.receiver, request)) return;
  chrome.downloads.download({
    url: message.href,
    filename: "REDS-" + request.mount + "-" + request.stamp + ".mp3",
    conflictAction: "uniquify",
    saveAs: false
  }).then(() => reply(true), () => reply(false));
  return true;
});
