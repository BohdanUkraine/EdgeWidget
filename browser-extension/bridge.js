// EdgeWidget: between YouTube Music's page (page.js, the page's own world) and the extension
// (background.js). Window messages one way, the extension's port the other.
(() => {
  'use strict';
  const api = globalThis.browser ?? globalThis.chrome;
  const TAG = 'edgewidget';
  let port = null;

  function connect() {
    try {
      port = api.runtime.connect({ name: 'ytm' });
    } catch (e) {
      port = null; // the extension was updated or removed: this page has to be reloaded
      return;
    }
    port.onMessage.addListener((cmd) => window.postMessage({ [TAG]: 'ext', cmd }, location.origin));
    port.onDisconnect.addListener(() => { port = null; });
  }

  window.addEventListener('message', (e) => {
    if (e.source !== window || !e.data || e.data[TAG] !== 'page')
      return;
    if (!port)
      connect();
    // plain data only, whatever the page put there
    if ('state' in e.data)
      port?.postMessage({ state: JSON.parse(JSON.stringify(e.data.state ?? null)) });
    else if (typeof e.data.event === 'string')
      port?.postMessage({ event: e.data.event.slice(0, 64) });
  });

  connect();
  window.postMessage({ [TAG]: 'ext', cmd: { type: 'report' } }, location.origin);
})();
