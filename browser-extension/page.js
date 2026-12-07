// EdgeWidget, inside YouTube Music's page (its main world, where the page's own player is):
// - says what plays: the song, its list, playing or not, where in it, repeat;
// - does what the widget asks: another song or list through the page's own navigation (the tab
//   stays, nothing reloads), play, pause, next, previous, seek, shuffle, repeat;
// - keeps the timeline the page gives the system (navigator.mediaSession) filled in: the page
//   stops doing it after a seek.
(() => {
  'use strict';
  const TAG = 'edgewidget';
  const ID = /^[A-Za-z0-9_-]{1,64}$/;
  const REPEAT = { NONE: 0, ONE: 1, ALL: 2 };
  const HOLD_PAUSE_MS = 800; // between songs the media stops for a moment: not a pause to report
  const META_WAIT_MS = 1500; // a new song's own words (artist, album, cover) follow it by a moment

  const player = () => document.getElementById('movie_player');
  const media = () => player()?.querySelector('video') ?? document.querySelector('video');
  const bar = () => document.querySelector('ytmusic-player-bar');
  const post = (message) => window.postMessage({ [TAG]: 'page', ...message }, location.origin);

  function biggestArtwork(meta) {
    let best = '';
    let size = -1;
    for (const a of Array.from(meta?.artwork ?? [])) {
      const s = parseInt(String(a.sizes || '0'), 10) || 0;
      if (s >= size) {
        best = String(a.src || '');
        size = s;
      }
    }
    return best;
  }

  // undefined: an ad plays (what was said before stands); null: no song loaded (its home page)
  function snapshot() {
    const p = player();
    const v = media();
    if (!p || !v || typeof p.getVideoData !== 'function')
      return null;
    if (p.classList.contains('ad-showing'))
      return undefined;
    const data = p.getVideoData() || {};
    if (!data.video_id)
      return null;
    const id = String(data.video_id);
    // the page's own words for the song, once they are about this one (they follow it by a moment)
    const meta = navigator.mediaSession?.metadata;
    const fresh = !!meta && !!meta.title && meta.title === data.title;
    const list = (typeof p.getPlaylistId === 'function' && p.getPlaylistId())
      || new URL(location.href).searchParams.get('list') || '';
    return {
      videoId: id,
      list: String(list),
      title: String((fresh ? meta.title : data.title) || ''),
      artist: String((fresh ? meta.artist : data.author) || ''),
      album: String((fresh && meta.album) || ''),
      artwork: (fresh && biggestArtwork(meta)) || `https://i.ytimg.com/vi/${id}/mqdefault.jpg`,
      playing: !v.paused && !v.ended,
      positionMs: Math.round((v.currentTime || 0) * 1000),
      durationMs: Number.isFinite(v.duration) ? Math.round(v.duration * 1000) : 0,
      repeat: REPEAT[bar()?.getAttribute('repeat-mode')] ?? 0,
      fresh,
    };
  }

  let lastKey = null;
  let lastAt = 0;
  let lastPlaying = false;
  let pausedSince = 0;
  let holdTimer = 0;
  let songId = '';
  let songSince = 0;
  let metaTimer = 0;
  function report(force) {
    const s = snapshot();
    if (s === undefined)
      return;
    const now = Date.now();
    if (s && s.videoId !== songId) {
      songId = s.videoId;
      songSince = now;
    }
    // a new song is said once, whole, not as its channel and thumbnail first and its artist,
    // album and cover a moment later
    if (s && !s.fresh && now - songSince < META_WAIT_MS) {
      clearTimeout(metaTimer);
      metaTimer = setTimeout(() => report(true), META_WAIT_MS - (now - songSince) + 50);
      return;
    }
    if (s)
      delete s.fresh;
    if (s && !s.playing && lastPlaying) {
      pausedSince = pausedSince || now;
      if (now - pausedSince < HOLD_PAUSE_MS) {
        clearTimeout(holdTimer);
        holdTimer = setTimeout(() => report(true), HOLD_PAUSE_MS + 50);
        return;
      }
    } else {
      pausedSince = 0;
    }
    const key = s ? [s.videoId, s.list, s.title, s.artist, s.album, s.artwork, s.playing, s.durationMs, s.repeat].join('\n') : '';
    if (!force && key === lastKey && now - lastAt < 5000)
      return; // the position alone: every few seconds is enough
    lastKey = key;
    lastAt = now;
    lastPlaying = !!s?.playing;
    post({ state: s });
  }

  function keepTimeline() {
    const v = media();
    const session = navigator.mediaSession;
    if (!v || !session || typeof session.setPositionState !== 'function')
      return;
    const duration = v.duration;
    if (!Number.isFinite(duration) || duration <= 0)
      return;
    try {
      session.setPositionState({
        duration,
        playbackRate: v.playbackRate || 1,
        position: Math.min(Math.max(v.currentTime || 0, 0), duration),
      });
    } catch (e) {
      // a state the browser refuses (mid-change): the next event sets it again
    }
  }

  function open(cmd) {
    const videoId = ID.test(cmd.videoId || '') ? cmd.videoId : '';
    const list = ID.test(cmd.list || '') ? cmd.list : '';
    const startMs = Number.isFinite(cmd.startMs) ? Math.max(0, cmd.startMs) : 0;
    if (!videoId && !list)
      return;
    const watch = {};
    if (videoId)
      watch.videoId = videoId;
    if (list)
      watch.playlistId = list;
    if (videoId && startMs >= 1000)
      watch.startTimeSeconds = Math.floor(startMs / 1000);
    const app = document.querySelector('ytmusic-app');
    if (app) {
      app.dispatchEvent(new CustomEvent('yt-navigate', {
        bubbles: true,
        composed: true,
        detail: { endpoint: { watchEndpoint: watch } },
      }));
      return;
    }
    const url = new URL('https://music.youtube.com/watch');
    if (videoId)
      url.searchParams.set('v', videoId);
    if (list)
      url.searchParams.set('list', list);
    location.assign(url.href); // the page isn't up yet: load it, still in this tab
  }

  function click(selector) {
    const button = bar()?.querySelector(selector);
    if (!button)
      return false;
    button.click();
    return true;
  }

  function setRepeat(mode, tries) {
    const now = REPEAT[bar()?.getAttribute('repeat-mode')] ?? 0;
    if (now === mode || tries <= 0 || !click('.repeat'))
      return; // the button goes none → all → one → none
    setTimeout(() => setRepeat(mode, tries - 1), 200);
  }

  function control(cmd) {
    const p = player();
    if (!p)
      return;
    switch (cmd.action) {
    case 'play':
      if (typeof p.playVideo === 'function')
        p.playVideo();
      else
        media()?.play();
      // Firefox may hold back sound in a tab nobody has touched yet: said, so it can be told
      setTimeout(() => { if (media()?.paused) post({ event: 'play-refused' }); }, 1500);
      break;
    case 'pause':
      if (typeof p.pauseVideo === 'function')
        p.pauseVideo();
      else
        media()?.pause();
      break;
    case 'next':
      if (!click('.next-button'))
        p.nextVideo?.();
      break;
    case 'previous':
      if (!click('.previous-button'))
        p.previousVideo?.();
      break;
    case 'seek':
      if (Number.isFinite(cmd.value))
        p.seekTo?.(Math.max(0, cmd.value) / 1000, true);
      break;
    case 'shuffle':
      click('.shuffle');
      break;
    case 'repeat':
      setRepeat(Number(cmd.value) | 0, 3);
      break;
    default:
      return;
    }
    setTimeout(() => report(true), 300);
  }

  window.addEventListener('message', (e) => {
    if (e.source !== window || !e.data || e.data[TAG] !== 'ext')
      return;
    const cmd = e.data.cmd || {};
    if (cmd.type === 'open')
      open(cmd);
    else if (cmd.type === 'control')
      control(cmd);
    else if (cmd.type === 'report')
      report(true);
  });

  // media events don't bubble; caught on their way down instead
  for (const type of ['play', 'playing', 'pause', 'ended', 'seeked', 'durationchange', 'loadedmetadata', 'ratechange']) {
    document.addEventListener(type, () => {
      keepTimeline();
      report(true);
      setTimeout(() => report(false), 700); // the song's data follows its media by a moment
    }, true);
  }
  document.addEventListener('yt-navigate-finish', () => setTimeout(() => report(true), 300));
  // the repeat button changes no media: its attribute is watched instead
  new MutationObserver(() => report(true)).observe(document, { subtree: true, attributeFilter: ['repeat-mode'] });

  setInterval(() => {
    const v = media();
    if (v && !v.paused) {
      keepTimeline(); // again: the page may have cleared it
      report(false);
    }
  }, 2500);
})();
