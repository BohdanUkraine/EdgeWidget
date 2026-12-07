// EdgeWidget: links YouTube Music's tabs in this browser to the widget on this computer, over a
// WebSocket to 127.0.0.1 only. The widget hears what the tab plays and nothing else; it asks for a
// song or list, play, pause and the rest, and the tab already open does it.
'use strict';
const api = globalThis.browser ?? globalThis.chrome;
const WIDGET = 'ws://127.0.0.1:47821/youtube-music';
const PROTOCOL = 2; // the widget turns an older extension away
const ID = /^[A-Za-z0-9_-]{1,64}$/;
const ACTIONS = new Set(['play', 'pause', 'next', 'previous', 'seek', 'shuffle', 'repeat']);

const tabs = new Map(); // tab id -> { port, state, seenAt, playedAt }
let pendingStart = null; // a tab opened for a song to go on from where it was: { tabId, videoId, startMs }
let socket = null;
let retryMs = 1000;

// The tab the widget means: one that plays, else the one that played last, else the newest.
function target() {
  let best = null;
  for (const t of tabs.values()) {
    if (!best) {
      best = t;
      continue;
    }
    // one that plays, then one with a song in it (a paused one over an empty home page), then
    // the one that played last, then the one heard from last
    const rank = (x) => [x.state?.playing ? 1 : 0, x.state ? 1 : 0, x.playedAt, x.seenAt];
    const a = rank(t);
    const b = rank(best);
    const i = a.findIndex((v, k) => v !== b[k]);
    if (i >= 0 && a[i] > b[i])
      best = t;
  }
  return best;
}

function send(message) {
  if (socket && socket.readyState === WebSocket.OPEN)
    socket.send(JSON.stringify(message));
}

function sendState() {
  const t = target();
  send({ type: 'state', tabs: tabs.size, tab: t?.state ?? null });
}

function watchUrl(videoId, list) {
  const url = new URL('https://music.youtube.com/watch');
  if (videoId)
    url.searchParams.set('v', videoId);
  if (list)
    url.searchParams.set('list', list);
  return url.href;
}

function open(message) {
  const videoId = ID.test(message.videoId || '') ? message.videoId : '';
  const list = ID.test(message.list || '') ? message.list : '';
  const startMs = Number.isFinite(message.startMs) ? Math.max(0, message.startMs) : 0;
  if (!videoId && !list)
    return;
  const t = target();
  if (t) {
    t.port.postMessage({ type: 'open', videoId, list, startMs });
    return;
  }
  // none open: a new one, which goes on from there once its song is up
  Promise.resolve(api.tabs.create({ url: watchUrl(videoId, list) })).then((tab) => {
    if (tab && videoId && startMs >= 3000)
      pendingStart = { tabId: tab.id, videoId, startMs };
  }, () => send({ type: 'event', what: 'tab-not-opened' }));
}

function control(message) {
  if (!ACTIONS.has(message.action))
    return;
  const t = target();
  if (!t?.state) {
    send({ type: 'event', what: 'no-tab-for-' + message.action });
    return;
  }
  t.port.postMessage({ type: 'control', action: message.action, value: Number(message.value) || 0 });
}

function onCommand(message) {
  if (message?.type === 'open')
    open(message);
  else if (message?.type === 'control')
    control(message);
}

function connect() {
  let ws;
  try {
    ws = new WebSocket(WIDGET);
  } catch (e) {
    retry();
    return;
  }
  ws.onopen = () => {
    socket = ws;
    retryMs = 1000;
    send({ type: 'hello', version: PROTOCOL, browser: navigator.userAgent.includes('Firefox/') ? 'firefox' : 'chromium' });
    sendState();
  };
  ws.onmessage = (e) => {
    let message;
    try {
      message = JSON.parse(e.data);
    } catch (err) {
      return;
    }
    onCommand(message);
  };
  ws.onclose = () => {
    if (socket === ws)
      socket = null;
    retry();
  };
}

function retry() {
  setTimeout(connect, retryMs); // the widget may start later, or restart
  retryMs = Math.min(retryMs * 2, 10000);
}

api.runtime.onConnect.addListener((port) => {
  const tab = port.sender?.tab;
  if (port.name !== 'ytm' || !tab || !String(port.sender.url || '').startsWith('https://music.youtube.com/'))
    return;
  const entry = { port, state: null, seenAt: Date.now(), playedAt: 0 };
  tabs.set(tab.id, entry); // a reload: its new page replaces the old
  port.onMessage.addListener((message) => {
    if (typeof message?.event === 'string') {
      send({ type: 'event', what: message.event });
      return;
    }
    entry.state = message?.state ?? null;
    entry.seenAt = Date.now();
    if (entry.state?.playing)
      entry.playedAt = entry.seenAt;
    const start = pendingStart;
    if (start && start.tabId === tab.id && entry.state?.videoId === start.videoId) {
      pendingStart = null;
      if (entry.state.positionMs < start.startMs - 3000)
        port.postMessage({ type: 'control', action: 'seek', value: start.startMs });
    }
    sendState();
  });
  port.onDisconnect.addListener(() => {
    if (tabs.get(tab.id) === entry)
      tabs.delete(tab.id);
    sendState();
  });
  sendState();
});

connect();
