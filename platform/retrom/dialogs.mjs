// Retrom additions: GPL-2.0-or-later.
// Custom in-page <dialog> modals replacing all SDL_Show*MessageBox and native alert/confirm/prompt calls.

const KIND_BUTTONS = {
  0: [{label: "OK", value: 1}],
  1: [{label: "OK", value: 1}, {label: "Cancel", value: 0}],
  2: [{label: "Quit", value: 1}, {label: "Cancel", value: 0}],
  3: [{label: "OK", value: 0}],
};

const DIALOG_CSS = [
  "max-width:min(90vw,34rem)",
  "max-height:85vh",
  "overflow:auto",
  "background:#171923",
  "color:#f3f4f6",
  "border:1px solid #4b5563",
  "border-radius:10px",
  "padding:20px 24px",
  "font:15px/1.5 system-ui,sans-serif",
  "box-shadow:0 20px 50px rgba(0,0,0,0.6)",
].join(";");

const PRIMARY_BTN_CSS = [
  "padding:8px 18px",
  "border-radius:6px",
  "background:#2563eb",
  "color:#fff",
  "border:1px solid #3b82f6",
  "font:inherit",
  "cursor:pointer",
].join(";");

const SECONDARY_BTN_CSS = [
  "padding:8px 18px",
  "border-radius:6px",
  "background:#2d3142",
  "color:#e5e7eb",
  "border:1px solid #4b5563",
  "font:inherit",
  "cursor:pointer",
].join(";");

function isolateKeyEvents(el) {
  const stop = (event) => {
    event.stopPropagation();
  };
  el.addEventListener("keydown", stop);
  el.addEventListener("keyup", stop);
  el.addEventListener("keypress", stop);
}

export function createDialogController(doc, resolveNative, resolveTextNative) {
  let activeDialog = null;
  let activeDismiss = null;

  const dismissActive = () => {
    const finish = activeDismiss;
    activeDismiss = null;
    if (finish) {
      finish();
    }
  };

  const cleanupElement = (dialog) => {
    if (activeDialog === dialog) {
      activeDialog = null;
    }
    if (dialog) {
      try {
        if (dialog.open) dialog.close();
      } catch {}
      dialog.remove();
    }
  };

  const show = (kind, titleText, messageText) => {
    dismissActive();

    const buttons = KIND_BUTTONS[kind] || KIND_BUTTONS[0];
    const cancelValue = buttons[buttons.length - 1].value;

    const dialog = doc.createElement("dialog");
    dialog.dataset.system3Dialog = String(kind);
    dialog.style.cssText = DIALOG_CSS;
    isolateKeyEvents(dialog);

    const heading = doc.createElement("h2");
    heading.textContent = titleText || "System3";
    heading.style.cssText = "margin:0 0 12px 0;font-size:17px;font-weight:600;color:#fff";

    const body = doc.createElement("p");
    body.textContent = messageText || "";
    body.style.cssText = "margin:0 0 18px 0;white-space:pre-wrap;word-break:break-word";

    const actions = doc.createElement("div");
    actions.style.cssText = "display:flex;justify-content:flex-end;gap:10px";

    let settled = false;
    const finish = (value) => {
      if (settled) return;
      settled = true;
      activeDismiss = null;
      cleanupElement(dialog);
      resolveNative(value);
    };

    activeDialog = dialog;
    activeDismiss = () => finish(0);

    dialog.addEventListener("cancel", (event) => {
      event.preventDefault();
      finish(cancelValue);
    });

    for (let i = 0; i < buttons.length; i++) {
      const spec = buttons[i];
      const btn = doc.createElement("button");
      btn.type = "button";
      btn.textContent = spec.label;
      btn.dataset.dialogValue = String(spec.value);
      btn.style.cssText = i === 0 ? PRIMARY_BTN_CSS : SECONDARY_BTN_CSS;
      btn.addEventListener("click", () => finish(spec.value));
      actions.append(btn);
    }

    dialog.append(heading, body, actions);
    doc.body.append(dialog);
    if (typeof dialog.showModal === "function") {
      dialog.showModal();
    } else {
      dialog.setAttribute("open", "");
    }
    const firstBtn = actions.querySelector("button");
    if (firstBtn) firstBtn.focus();
  };

  const showTextInput = (titleText, initialText, maxLen) => {
    dismissActive();

    const dialog = doc.createElement("dialog");
    dialog.dataset.system3TextDialog = "1";
    dialog.style.cssText = DIALOG_CSS;
    isolateKeyEvents(dialog);

    const heading = doc.createElement("h2");
    heading.textContent = titleText || "Text Input";
    heading.style.cssText = "margin:0 0 12px 0;font-size:17px;font-weight:600;color:#fff";

    const form = doc.createElement("form");
    form.style.cssText = "display:flex;flex-direction:column;gap:14px;min-width:min(76vw,22rem)";

    const input = doc.createElement("input");
    input.type = "text";
    input.value = typeof initialText === "string" ? initialText : "";
    if (Number.isFinite(maxLen) && maxLen > 0) {
      input.maxLength = maxLen | 0;
    }
    input.style.cssText = [
      "width:100%",
      "box-sizing:border-box",
      "padding:8px 10px",
      "border-radius:6px",
      "border:1px solid #4b5563",
      "background:#0f1117",
      "color:#f9fafb",
      "font:15px/1.4 system-ui,sans-serif",
    ].join(";");

    const actions = doc.createElement("div");
    actions.style.cssText = "display:flex;justify-content:flex-end;gap:10px";

    const okBtn = doc.createElement("button");
    okBtn.type = "submit";
    okBtn.textContent = "OK";
    okBtn.style.cssText = PRIMARY_BTN_CSS;

    const cancelBtn = doc.createElement("button");
    cancelBtn.type = "button";
    cancelBtn.textContent = "Cancel";
    cancelBtn.style.cssText = SECONDARY_BTN_CSS;

    let settled = false;
    const finish = (accepted, value) => {
      if (settled) return;
      settled = true;
      activeDismiss = null;
      cleanupElement(dialog);
      resolveTextNative(accepted, value);
    };

    activeDialog = dialog;
    activeDismiss = () => finish(false, "");

    dialog.addEventListener("cancel", (event) => {
      event.preventDefault();
      finish(false, "");
    });

    cancelBtn.addEventListener("click", () => finish(false, ""));
    form.addEventListener("submit", (event) => {
      event.preventDefault();
      const val = input.value;
      if (val.length === 0) {
        finish(false, "");
        return;
      }
      finish(true, val);
    });

    actions.append(okBtn, cancelBtn);
    form.append(input, actions);
    dialog.append(heading, form);
    doc.body.append(dialog);
    if (typeof dialog.showModal === "function") {
      dialog.showModal();
    } else {
      dialog.setAttribute("open", "");
    }
    input.focus();
    input.select();
  };

  const dispose = () => {
    dismissActive();
  };

  return {show, showTextInput, dispose};
}
