// Retrom additions: GPL-2.0-or-later. Web Audio output with host volume & pause/resume control.

export function openAudio(doc, canvas) {
  const AudioCtx = globalThis.AudioContext || globalThis.webkitAudioContext;
  if (!AudioCtx) {
    return {
      getDestNode: () => null,
      setVolume: () => {},
      pause: async () => {},
      resume: async () => {},
      close: async () => {},
    };
  }

  const context = new AudioCtx({latencyHint: "balanced"});
  const masterGain = context.createGain();
  masterGain.gain.value = 1;
  masterGain.connect(context.destination);

  let paused = false;
  let closed = false;

  const tryResume = () => {
    if (!paused && !closed && context.state === "suspended") {
      void context.resume().catch(() => {});
    }
  };

  const gestureEvents = ["keydown", "pointerdown", "mousedown", "touchstart"];
  const gestureTargets = [doc, canvas].filter(Boolean);
  for (const el of gestureTargets) {
    for (const type of gestureEvents) {
      el.addEventListener(type, tryResume, {passive: true, capture: true});
    }
  }

  const onVisibility = () => {
    if (doc && doc.visibilityState === "visible") {
      tryResume();
    }
  };
  doc?.addEventListener("visibilitychange", onVisibility);

  return {
    getDestNode() {
      tryResume();
      return masterGain;
    },
    setVolume(value) {
      const clamped = Math.max(0, Math.min(1, Number.isFinite(value) ? value : 1));
      masterGain.gain.value = clamped;
    },
    async pause() {
      paused = true;
      if (!closed && context.state === "running") {
        await context.suspend().catch(() => {});
      }
    },
    async resume() {
      paused = false;
      if (!closed && context.state === "suspended") {
        await context.resume().catch(() => {});
      }
    },
    async close() {
      closed = true;
      doc?.removeEventListener("visibilitychange", onVisibility);
      for (const el of gestureTargets) {
        for (const type of gestureEvents) {
          el.removeEventListener(type, tryResume, {capture: true});
        }
      }
      if (context.state !== "closed") {
        await context.close().catch(() => {});
      }
    },
  };
}
