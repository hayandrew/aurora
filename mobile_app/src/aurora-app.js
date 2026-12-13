/* Aurora Native Mobile App Controller (iOS & Android via Capacitor)
 * Integrates panel discovery (mDNS + LAN ping), multi-panel switching,
 * and in-app SoftAP / STA Wi-Fi onboarding directly into the existing Web UI.
 */
(function () {
  "use strict";

  const bridge = window.AuroraBridge;
  if (!bridge || !bridge.isNativeApp) return;

  const STORAGE_SAVED_PANELS = "aurora.savedPanels.v1";
  const SETUP_AP_BASE = "http://192.168.4.1";
  const SETUP_AP_PREFIX = "Aurora-Setup";

  const NativePlugin =
    (window.Capacitor &&
      window.Capacitor.Plugins &&
      window.Capacitor.Plugins.AuroraNative) ||
    null;

  let savedPanels = loadSavedPanels();
  let isDiscovering = false;
  let activeTab = "panels"; // "panels" | "setup"

  // Setup wizard state
  let setupTargetBase = SETUP_AP_BASE; // SETUP_AP_BASE for new panel, or active panel base for "Change Wi-Fi"
  let setupModeType = "new"; // "new" | "reconfigure"
  let setupStage = "join"; // "join" | "configure" | "verifying" | "handoff"
  let setupDefaultHost = "aurora.local";
  let setupDeviceId = "";
  let setupApSsid = SETUP_AP_PREFIX;
  let setupApPollTimer = null;
  let setupBoundToSoftAp = false;
  let lastStatusConnected = false;

  function loadSavedPanels() {
    try {
      const raw = localStorage.getItem(STORAGE_SAVED_PANELS);
      const parsed = raw ? JSON.parse(raw) : [];
      return Array.isArray(parsed) ? parsed : [];
    } catch (_) {
      return [];
    }
  }

  function persistSavedPanels() {
    try {
      localStorage.setItem(STORAGE_SAVED_PANELS, JSON.stringify(savedPanels));
    } catch (_) {}
  }

  function escapeHtml(str) {
    return String(str || "").replace(
      /[&<>"']/g,
      (c) =>
        ({
          "&": "&amp;",
          "<": "&lt;",
          ">": "&gt;",
          '"': "&quot;",
          "'": "&#39;",
        })[c],
    );
  }

  function panelDisplayName(panel) {
    if (!panel) return "Select Panel";
    if (panel.panelName) return panel.panelName;
    if (panel.deviceId) return `Aurora #${panel.deviceId}`;
    if (panel.hostname) return panel.hostname.replace(/\.local$/i, "");
    if (panel.ip) return panel.ip;
    return "Aurora Panel";
  }

  function preferredBaseForPanel(panel) {
    if (!panel) return "";
    if (panel.ip && panel.ip !== "0.0.0.0" && panel.ip !== "192.168.4.1") {
      return `http://${panel.ip}`;
    }
    if (panel.hostname) {
      return `http://${panel.hostname}`;
    }
    return panel.baseUrl || "";
  }

  function upsertPanelRecord(info) {
    if (!info) return null;
    const cleanIp =
      info.ip && info.ip !== "0.0.0.0" && info.ip !== "192.168.4.1"
        ? String(info.ip).trim()
        : "";
    const cleanHost = info.hostname
      ? String(info.hostname).trim().replace(/^https?:\/\//i, "").replace(/\/+$/, "")
      : "";
    const cleanId = info.deviceId ? String(info.deviceId).trim().toUpperCase() : "";
    if (!cleanId && !cleanIp && !cleanHost) return null;

    let idx = -1;
    if (cleanId) {
      idx = savedPanels.findIndex((p) => p.deviceId === cleanId);
    }
    if (idx < 0 && cleanHost) {
      idx = savedPanels.findIndex(
        (p) => p.hostname && p.hostname.toLowerCase() === cleanHost.toLowerCase(),
      );
    }
    if (idx < 0 && cleanIp) {
      idx = savedPanels.findIndex((p) => p.ip === cleanIp);
    }

    const prev = idx >= 0 ? savedPanels[idx] : {};
    const merged = {
      deviceId: cleanId || prev.deviceId || "",
      panelName:
        info.panelName !== undefined
          ? String(info.panelName || "").trim()
          : prev.panelName || "",
      hostname: cleanHost || prev.hostname || "",
      ip: cleanIp || prev.ip || "",
      chip: info.chip || prev.chip || "",
      online: info.online !== undefined ? !!info.online : !!prev.online,
      lastSeen: info.online ? Date.now() : prev.lastSeen || 0,
    };
    merged.baseUrl = preferredBaseForPanel(merged);

    if (idx >= 0) {
      savedPanels[idx] = merged;
    } else {
      savedPanels.unshift(merged);
    }
    persistSavedPanels();
    return merged;
  }

  function findActivePanelRecord() {
    const base = bridge.getApiBase();
    if (!base) return null;
    const hostOnly = base.replace(/^https?:\/\//i, "").toLowerCase();
    const cache = bridge.getUiCache();
    if (cache && cache.deviceId) {
      const byId = savedPanels.find((p) => p.deviceId === cache.deviceId);
      if (byId) return byId;
    }
    return (
      savedPanels.find(
        (p) =>
          (p.ip && p.ip.toLowerCase() === hostOnly) ||
          (p.hostname && p.hostname.toLowerCase() === hostOnly) ||
          (p.baseUrl && p.baseUrl.toLowerCase() === base.toLowerCase()),
      ) || null
    );
  }

  async function rawPingBase(baseUrl, timeoutMs = 1900) {
    const clean = bridge.normalizeBaseUrl(baseUrl);
    if (!clean) return null;
    const ctrl = new AbortController();
    const timer = setTimeout(() => ctrl.abort(), timeoutMs);
    try {
      const res = await fetch(`${clean}/api/ping?t=${Date.now()}`, {
        cache: "no-store",
        signal: ctrl.signal,
      });
      if (!res.ok) return null;
      const data = await res.json();
      if (!data || !data.ok) return null;
      return { ...data, probedBase: clean };
    } catch (_) {
      return null;
    } finally {
      clearTimeout(timer);
    }
  }

  // --- Header Pill, Hamburger Menu & Settings Enhancements ---
  function updateHeaderPanelPill() {
    const textEl = document.getElementById("status-text");
    const dotEl = document.getElementById("status-dot");
    if (!textEl) return;
    textEl.dataset.appManaged = "1";

    const activeBase = bridge.getApiBase();
    const record = findActivePanelRecord();
    if (!activeBase) {
      textEl.textContent = "Select Panel";
      if (dotEl) dotEl.classList.add("disconnected");
      return;
    }

    const label = record
      ? panelDisplayName(record)
      : activeBase.replace(/^https?:\/\//i, "");
    textEl.textContent = lastStatusConnected ? label : `${label} · Offline`;
    if (dotEl) dotEl.classList.toggle("disconnected", !lastStatusConnected);
  }

  function enhanceExistingUiChrome() {
    // 1. Upgrade top-left status badge into a 1-tap Panel Switcher pill
    const badge = document.querySelector(".sticky-header .status-badge");
    if (badge && !badge.classList.contains("app-panel-pill")) {
      badge.classList.add("app-panel-pill");
      badge.setAttribute("role", "button");
      badge.setAttribute("tabindex", "0");
      badge.setAttribute("aria-haspopup", "dialog");
      badge.setAttribute("aria-label", "Switch or set up Aurora panel");
      badge.title = "Switch or set up Aurora panel";
      const caret = document.createElement("span");
      caret.className = "app-pill-caret";
      caret.setAttribute("aria-hidden", "true");
      caret.innerHTML =
        '<svg width="12" height="12" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.6" stroke-linecap="round" stroke-linejoin="round"><path d="M6 9l6 6 6-6"/></svg>';
      badge.appendChild(caret);

      badge.addEventListener("click", () => openAppModal("panels"));
      badge.addEventListener("keydown", (e) => {
        if (e.key === "Enter" || e.key === " ") {
          e.preventDefault();
          openAppModal("panels");
        }
      });
    }

    // 2. Add "Panels & Setup" item to top-right navigation menu
    const navMenu = document.getElementById("header-nav-dropdown");
    if (navMenu && !document.getElementById("header-nav-panels")) {
      const btn = document.createElement("a");
      btn.href = "#panels";
      btn.id = "header-nav-panels";
      btn.className = "header-nav-item";
      btn.innerHTML =
        '<svg aria-hidden="true" width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="2" y="3" width="20" height="14" rx="2"/><path d="M8 21h8M12 17v4"/></svg><span>Panels &amp; Setup</span>';
      btn.addEventListener("click", (e) => {
        e.preventDefault();
        if (typeof window.setHeaderNavOpen === "function") {
          window.setHeaderNavOpen(false);
        }
        openAppModal("panels");
      });
      navMenu.prepend(btn);
    }

    // 3. Intercept Settings -> "Change Wi-Fi" (/wifi) and add "Switch Panel"
    const wifiActions = document.querySelector("#page-settings .wifi-actions");
    if (wifiActions) {
      const changeLink = wifiActions.querySelector('a[href="/wifi"]');
      if (changeLink && !changeLink.dataset.appBound) {
        changeLink.dataset.appBound = "1";
        changeLink.addEventListener("click", (e) => {
          e.preventDefault();
          openReconfigureCurrentPanelWifi();
        });
      }
      if (!document.getElementById("settings-switch-panel-btn")) {
        const switchBtn = document.createElement("button");
        switchBtn.type = "button";
        switchBtn.id = "settings-switch-panel-btn";
        switchBtn.className = "btn-secondary";
        switchBtn.textContent = "Switch Panel";
        switchBtn.addEventListener("click", () => openAppModal("panels"));
        wifiActions.prepend(switchBtn);
      }
    }
  }

  // --- Modal Injection & Light-Dismiss Fallback ---
  function buildAppModalDom() {
    if (document.getElementById("aurora-app-modal")) return;

    const dlg = document.createElement("dialog");
    dlg.id = "aurora-app-modal";
    dlg.className = "aurora-app-modal";
    dlg.setAttribute("aria-labelledby", "aurora-app-modal-title");
    dlg.setAttribute("closedby", "any");

    dlg.innerHTML = `
      <div class="app-modal-head">
        <div class="app-modal-title-group">
          <h1 id="aurora-app-modal-title" class="app-modal-title">Aurora Panels</h1>
          <span id="aurora-app-modal-sub" class="app-modal-subtitle">Discover, switch, or set up a panel on Wi-Fi</span>
        </div>
        <button type="button" class="app-modal-close" id="app-modal-close-btn" aria-label="Close panels dialog">
          <svg aria-hidden="true" width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round"><path d="M18 6L6 18M6 6l12 12"/></svg>
        </button>
      </div>

      <div class="app-tabs" role="tablist" aria-label="Panel management">
        <button type="button" role="tab" id="app-tab-panels" class="app-tab-btn active" aria-selected="true">
          My Panels
        </button>
        <button type="button" role="tab" id="app-tab-setup" class="app-tab-btn" aria-selected="false">
          + Set Up Panel
        </button>
      </div>

      <div class="app-modal-body">
        <div id="app-pane-panels">
          <div class="app-section-bar">
            <span class="app-section-label">Panels on Network</span>
            <button type="button" class="app-mini-btn" id="app-discover-btn">
              <span id="app-discover-spinner" class="app-spinner" hidden></span>
              <span id="app-discover-label">Scan Network</span>
            </button>
          </div>

          <div id="app-panels-alert" class="app-alert error" hidden role="alert"></div>
          <div id="app-panel-list" class="app-panel-list" style="margin-top: 10px"></div>

          <div class="app-manual-box" style="margin-top: 14px">
            <span class="app-section-label">Connect by IP or Hostname</span>
            <form id="app-manual-form" class="app-input-row">
              <input
                type="text"
                id="app-manual-host"
                class="app-text-input"
                placeholder="e.g. 192.168.1.50 or aurora.local"
                autocapitalize="none"
                autocorrect="off"
                spellcheck="false"
              />
              <button type="submit" class="app-primary-btn" id="app-manual-btn">Connect</button>
            </form>
          </div>
        </div>

        <div id="app-pane-setup" hidden></div>
      </div>
    `;

    document.body.appendChild(dlg);

    // Safari / WKWebView fallback for <dialog closedby="any">
    if (!("closedBy" in HTMLDialogElement.prototype)) {
      const outside = (e) => {
        const r = dlg.getBoundingClientRect();
        return (
          e.clientX < r.left ||
          e.clientX > r.right ||
          e.clientY < r.top ||
          e.clientY > r.bottom
        );
      };
      let pressedOutside = false;
      dlg.addEventListener("pointerdown", (e) => {
        pressedOutside = e.target === dlg && outside(e);
      });
      dlg.addEventListener("pointerup", (e) => {
        if (pressedOutside && e.target === dlg && outside(e)) {
          closeAppModal();
        }
        pressedOutside = false;
      });
    }

    dlg.addEventListener("close", () => {
      stopSetupApBackgroundPoll();
    });

    document
      .getElementById("app-modal-close-btn")
      .addEventListener("click", closeAppModal);
    document
      .getElementById("app-tab-panels")
      .addEventListener("click", () => switchModalTab("panels"));
    document.getElementById("app-tab-setup").addEventListener("click", () => {
      startNewPanelSetupWizard();
      switchModalTab("setup");
    });
    document
      .getElementById("app-discover-btn")
      .addEventListener("click", () => discoverPanelsOnLan(true));
    document
      .getElementById("app-manual-form")
      .addEventListener("submit", onManualConnectSubmit);
  }

  function openAppModal(tab = "panels") {
    buildAppModalDom();
    const dlg = document.getElementById("aurora-app-modal");
    if (tab === "setup") {
      switchModalTab("setup");
    } else {
      switchModalTab("panels");
      renderPanelList();
      discoverPanelsOnLan(false);
    }
    if (dlg && !dlg.open) {
      dlg.showModal();
    }
  }

  async function closeAppModal() {
    stopSetupApBackgroundPoll();
    if (setupBoundToSoftAp) {
      await releaseSetupApConnection();
    }
    const dlg = document.getElementById("aurora-app-modal");
    if (dlg && dlg.open) {
      dlg.close();
    }
  }

  function switchModalTab(tab) {
    activeTab = tab === "setup" ? "setup" : "panels";
    const tabPanels = document.getElementById("app-tab-panels");
    const tabSetup = document.getElementById("app-tab-setup");
    const panePanels = document.getElementById("app-pane-panels");
    const paneSetup = document.getElementById("app-pane-setup");

    const isPanels = activeTab === "panels";
    if (tabPanels) {
      tabPanels.classList.toggle("active", isPanels);
      tabPanels.setAttribute("aria-selected", isPanels ? "true" : "false");
    }
    if (tabSetup) {
      tabSetup.classList.toggle("active", !isPanels);
      tabSetup.setAttribute("aria-selected", !isPanels ? "true" : "false");
    }
    if (panePanels) panePanels.hidden = !isPanels;
    if (paneSetup) paneSetup.hidden = isPanels;

    if (isPanels) {
      stopSetupApBackgroundPoll();
      renderPanelList();
    }
  }

  // --- Network Discovery (Native mDNS + Saved Panel Ping + Default Host Ping) ---
  async function discoverPanelsOnLan(userTriggered) {
    if (isDiscovering) return;
    isDiscovering = true;

    const btn = document.getElementById("app-discover-btn");
    const spin = document.getElementById("app-discover-spinner");
    const lbl = document.getElementById("app-discover-label");
    const alertEl = document.getElementById("app-panels-alert");
    if (alertEl && userTriggered) alertEl.hidden = true;
    if (btn) btn.disabled = true;
    if (spin) spin.hidden = false;
    if (lbl) lbl.textContent = "Scanning...";

    try {
      const candidateBases = new Set();
      savedPanels.forEach((p) => {
        if (p.ip) candidateBases.add(`http://${p.ip}`);
        if (p.hostname) candidateBases.add(`http://${p.hostname}`);
      });
      candidateBases.add("http://aurora.local");

      // Run native mDNS/Bonjour discovery in parallel if running in iOS/Android shell
      let mdnsServices = [];
      if (NativePlugin && typeof NativePlugin.discoverPanels === "function") {
        try {
          const res = await NativePlugin.discoverPanels({ timeoutMs: 2600 });
          if (res && Array.isArray(res.panels)) {
            mdnsServices = res.panels;
          }
        } catch (_) {}
      }

      mdnsServices.forEach((svc) => {
        const portSuffix = svc.port && svc.port !== 80 ? `:${svc.port}` : "";
        if (svc.ip) candidateBases.add(`http://${svc.ip}${portSuffix}`);
        if (svc.hostname) {
          const h = svc.hostname.replace(/\.$/, "");
          candidateBases.add(`http://${h}${portSuffix}`);
        }
      });

      const onlineIds = new Set();
      const onlineHosts = new Set();

      const results = await Promise.all(
        Array.from(candidateBases).map((base) => rawPingBase(base, 2000)),
      );

      for (const ping of results) {
        if (!ping || ping.setupMode) continue;
        const rec = upsertPanelRecord({
          deviceId: ping.deviceId,
          panelName: ping.panelName,
          hostname: ping.hostname,
          ip: ping.ip,
          chip: ping.chip,
          online: true,
        });
        if (rec) {
          if (rec.deviceId) onlineIds.add(rec.deviceId);
          if (rec.hostname) onlineHosts.add(rec.hostname.toLowerCase());
        }
      }

      // Mark non-responding saved panels offline (and keep active panel's base IP updated if DHCP changed)
      const currentBase = bridge.getApiBase();
      const activeRecord = findActivePanelRecord();
      savedPanels.forEach((p) => {
        const isUp =
          (p.deviceId && onlineIds.has(p.deviceId)) ||
          (p.hostname && onlineHosts.has(p.hostname.toLowerCase()));
        p.online = isUp;
      });
      persistSavedPanels();

      // Auto-select first online panel if none is currently selected
      if (!currentBase) {
        const firstOnline = savedPanels.find((p) => p.online);
        if (firstOnline) {
          selectPanelRecord(firstOnline, false);
        }
      } else if (activeRecord && activeRecord.online) {
        // If panel got a new DHCP IP on the router, transparently update active base!
        const bestBase = preferredBaseForPanel(activeRecord);
        if (bestBase && bestBase !== currentBase) {
          bridge.setApiBase(bestBase, { forceReload: true });
        }
      }
    } finally {
      isDiscovering = false;
      if (btn) btn.disabled = false;
      if (spin) spin.hidden = true;
      if (lbl) lbl.textContent = "Scan Network";
      renderPanelList();
      updateHeaderPanelPill();
    }
  }

  function selectPanelRecord(panel, closeDialog = true) {
    const targetBase = preferredBaseForPanel(panel);
    if (!targetBase) return;
    bridge.setApiBase(targetBase, { forceReload: true });
    renderPanelList();
    updateHeaderPanelPill();
    if (closeDialog) {
      closeAppModal();
    }
  }

  function removeSavedPanel(index) {
    const removed = savedPanels[index];
    if (!removed) return;
    const active = findActivePanelRecord();
    savedPanels.splice(index, 1);
    persistSavedPanels();
    if (
      active &&
      ((removed.deviceId && active.deviceId === removed.deviceId) ||
        removed.baseUrl === active.baseUrl)
    ) {
      const fallback = savedPanels.find((p) => p.online) || savedPanels[0];
      bridge.setApiBase(fallback ? preferredBaseForPanel(fallback) : "", {
        forceReload: true,
      });
    }
    renderPanelList();
    updateHeaderPanelPill();
  }

  function renderPanelList() {
    const listEl = document.getElementById("app-panel-list");
    if (!listEl) return;

    if (savedPanels.length === 0) {
      listEl.innerHTML = isDiscovering
        ? '<div class="app-empty-box">Scanning your Wi-Fi network for Aurora panels...</div>'
        : '<div class="app-empty-box">No Aurora panels found yet.<br>Power on your panel and tap <strong>+ Set Up Panel</strong> above, or enter its IP address below.</div>';
      return;
    }

    const activeRecord = findActivePanelRecord();
    listEl.innerHTML = "";

    savedPanels.forEach((panel, idx) => {
      const isSelected =
        activeRecord &&
        ((panel.deviceId && activeRecord.deviceId === panel.deviceId) ||
          panel.baseUrl === activeRecord.baseUrl);

      const card = document.createElement("div");
      card.className = `app-panel-card${isSelected ? " is-selected" : ""}`;

      const metaParts = [];
      if (panel.hostname) metaParts.push(panel.hostname);
      if (panel.ip) metaParts.push(panel.ip);

      const mainBtn = document.createElement("button");
      mainBtn.type = "button";
      mainBtn.className = "app-panel-main";
      mainBtn.innerHTML = `
        <div class="app-panel-title-row">
          <span class="app-panel-name">${escapeHtml(panelDisplayName(panel))}</span>
          <span class="app-panel-status ${panel.online ? "online" : "offline"}">${panel.online ? "Online" : "Saved"}</span>
          ${panel.chip ? `<span class="app-panel-chip">${escapeHtml(panel.chip)}</span>` : ""}
        </div>
        <span class="app-panel-meta">${escapeHtml(metaParts.join(" · ") || panel.baseUrl)}</span>
      `;
      mainBtn.addEventListener("click", () => selectPanelRecord(panel, true));

      const actions = document.createElement("div");
      actions.className = "app-panel-actions";

      const removeBtn = document.createElement("button");
      removeBtn.type = "button";
      removeBtn.className = "app-panel-remove";
      removeBtn.title = "Forget panel";
      removeBtn.setAttribute(
        "aria-label",
        `Forget ${panelDisplayName(panel)}`,
      );
      removeBtn.innerHTML =
        '<svg aria-hidden="true" width="15" height="15" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round"><path d="M18 6L6 18M6 6l12 12"/></svg>';
      removeBtn.addEventListener("click", (e) => {
        e.stopPropagation();
        removeSavedPanel(idx);
      });

      actions.appendChild(removeBtn);
      card.appendChild(mainBtn);
      card.appendChild(actions);
      listEl.appendChild(card);
    });
  }

  async function onManualConnectSubmit(e) {
    e.preventDefault();
    const inp = document.getElementById("app-manual-host");
    const btn = document.getElementById("app-manual-btn");
    const alertEl = document.getElementById("app-panels-alert");
    if (!inp || !btn) return;

    const candidate = bridge.normalizeBaseUrl(inp.value);
    if (!candidate) return;

    if (alertEl) alertEl.hidden = true;
    btn.disabled = true;
    btn.textContent = "Checking...";

    try {
      const ping = await rawPingBase(candidate, 3000);
      if (ping && ping.setupMode) {
        // User entered 192.168.4.1 while connected to Setup AP -> jump straight to Wi-Fi configuration!
        setupModeType = "new";
        setupTargetBase = candidate;
        switchModalTab("setup");
        await enterSetupConfigureStage(ping);
        return;
      }
      if (!ping) {
        // Try /api/status fallback in case panel runs older firmware without /api/ping
        const ctrl = new AbortController();
        const t = setTimeout(() => ctrl.abort(), 3000);
        const stRes = await fetch(`${candidate}/api/status`, {
          signal: ctrl.signal,
        }).finally(() => clearTimeout(t));
        if (!stRes.ok) throw new Error("Panel did not respond");
        const st = await stRes.json();
        const rec = upsertPanelRecord({
          deviceId: st.deviceId,
          panelName: st.panelName,
          hostname: st.hostname,
          ip: st.ip,
          chip: st.chip,
          online: true,
        });
        inp.value = "";
        if (rec) selectPanelRecord(rec, true);
        else {
          bridge.setApiBase(candidate, { forceReload: true });
          closeAppModal();
        }
        return;
      }

      const rec = upsertPanelRecord({
        deviceId: ping.deviceId,
        panelName: ping.panelName,
        hostname: ping.hostname,
        ip: ping.ip,
        chip: ping.chip,
        online: true,
      });
      inp.value = "";
      if (rec) {
        selectPanelRecord(rec, true);
      } else {
        bridge.setApiBase(candidate, { forceReload: true });
        closeAppModal();
      }
    } catch (_) {
      if (alertEl) {
        alertEl.textContent = `Could not reach an Aurora panel at ${candidate}. Make sure your phone is on the same Wi-Fi network.`;
        alertEl.hidden = false;
      }
    } finally {
      btn.disabled = false;
      btn.textContent = "Connect";
    }
  }

  // --- In-App Panel Wi-Fi Onboarding & Reconfiguration Wizard ---
  function previewSetupHostname(rawName) {
    let slug = String(rawName || "")
      .toLowerCase()
      .trim()
      .replace(/[^a-z0-9 _-]+/g, "")
      .replace(/[\s_-]+/g, "-")
      .replace(/^-+|-+$/g, "");
    if (!slug) return setupDefaultHost;
    let host =
      slug === "aurora" || slug.startsWith("aurora-") ? slug : `aurora-${slug}`;
    host = host.slice(0, 32).replace(/-+$/g, "");
    return host ? `${host}.local` : setupDefaultHost;
  }

  function stopSetupApBackgroundPoll() {
    if (setupApPollTimer) {
      clearInterval(setupApPollTimer);
      setupApPollTimer = null;
    }
  }

  async function releaseSetupApConnection() {
    setupBoundToSoftAp = false;
    if (
      NativePlugin &&
      typeof NativePlugin.disconnectSetupAp === "function"
    ) {
      try {
        await NativePlugin.disconnectSetupAp();
      } catch (_) {}
    }
  }

  function startNewPanelSetupWizard() {
    stopSetupApBackgroundPoll();
    setupModeType = "new";
    setupTargetBase = SETUP_AP_BASE;
    setupStage = "join";
    setupDefaultHost = "aurora.local";
    setupDeviceId = "";
    setupApSsid = SETUP_AP_PREFIX;
    renderSetupJoinStep();
    startSetupApBackgroundDetection();
  }

  async function openReconfigureCurrentPanelWifi() {
    const currentBase = bridge.getApiBase();
    if (!currentBase) {
      startNewPanelSetupWizard();
      openAppModal("setup");
      return;
    }
    stopSetupApBackgroundPoll();
    setupModeType = "reconfigure";
    setupTargetBase = currentBase;
    openAppModal("setup");
    await enterSetupConfigureStage(null);
  }

  function startSetupApBackgroundDetection() {
    stopSetupApBackgroundPoll();
    let checking = false;
    const checkOnce = async () => {
      if (checking || activeTab !== "setup" || setupStage !== "join") return;
      checking = true;
      try {
        const info = await fetchSetupPanelInfo(SETUP_AP_BASE, 1500);
        if (info && activeTab === "setup" && setupStage === "join") {
          stopSetupApBackgroundPoll();
          await enterSetupConfigureStage(info);
        }
      } finally {
        checking = false;
      }
    };
    checkOnce();
    setupApPollTimer = setInterval(checkOnce, 1800);
  }

  async function fetchSetupPanelInfo(baseUrl, timeoutMs = 2500) {
    const ctrl = new AbortController();
    const timer = setTimeout(() => ctrl.abort(), timeoutMs);
    try {
      const res = await fetch(`${baseUrl}/api/wifi/info?t=${Date.now()}`, {
        cache: "no-store",
        signal: ctrl.signal,
      });
      if (!res.ok) return null;
      return await res.json();
    } catch (_) {
      return null;
    } finally {
      clearTimeout(timer);
    }
  }

  function renderSetupJoinStep(errorMsg = "", showSettingsFallback = false) {
    const pane = document.getElementById("app-pane-setup");
    if (!pane) return;

    pane.innerHTML = `
      <div class="app-setup-card highlight">
        <span class="app-section-label">Step 1 of 2 · Connect to Panel</span>
        <div style="font-size: 1.02rem; font-weight: 700;">Power on your new Aurora panel</div>
        <div style="font-size: 0.85rem; color: var(--text-muted); line-height: 1.48;">
          New or reset panels display a Wi-Fi icon and broadcast an <strong>Aurora-Setup</strong> hotspot. Tap below to connect directly inside the app.
        </div>
        ${errorMsg ? `<div class="app-alert info" role="status">${escapeHtml(errorMsg)}</div>` : ""}
        <button type="button" class="app-primary-btn" id="app-join-ap-btn">
          Connect to Aurora-Setup
        </button>
        <div class="app-btn-row" ${showSettingsFallback ? "" : 'style="margin-top: 2px"'}>
          <button type="button" class="app-secondary-btn" id="app-open-wifi-settings-btn" style="flex: 1">
            Open Wi-Fi Settings
          </button>
          <button type="button" class="app-secondary-btn" id="app-check-ap-btn">
            I'm Connected
          </button>
        </div>
      </div>
      <div class="app-alert info">
        Waiting automatically for <strong>Aurora-Setup</strong>&hellip; As soon as your phone joins the panel hotspot, Step 2 opens automatically.
      </div>
    `;

    document
      .getElementById("app-join-ap-btn")
      .addEventListener("click", onJoinSetupApClick);
    document
      .getElementById("app-open-wifi-settings-btn")
      .addEventListener("click", async () => {
        if (
          NativePlugin &&
          typeof NativePlugin.openWifiSettings === "function"
        ) {
          try {
            await NativePlugin.openWifiSettings();
          } catch (_) {}
        }
      });
    document
      .getElementById("app-check-ap-btn")
      .addEventListener("click", async () => {
        const info = await fetchSetupPanelInfo(SETUP_AP_BASE, 2500);
        if (info) {
          stopSetupApBackgroundPoll();
          await enterSetupConfigureStage(info);
        } else {
          renderSetupJoinStep(
            "Not connected to Aurora-Setup yet. Join the 'Aurora-Setup-XXXX' Wi-Fi network and return here.",
            true,
          );
        }
      });
  }

  async function onJoinSetupApClick() {
    const btn = document.getElementById("app-join-ap-btn");
    if (btn) {
      btn.disabled = true;
      btn.innerHTML =
        '<span class="app-spinner"></span><span>Connecting to Aurora-Setup...</span>';
    }

    // First check if phone is already on Aurora-Setup!
    const existingInfo = await fetchSetupPanelInfo(SETUP_AP_BASE, 1400);
    if (existingInfo) {
      stopSetupApBackgroundPoll();
      await enterSetupConfigureStage(existingInfo);
      return;
    }

    if (
      !NativePlugin ||
      typeof NativePlugin.connectToSetupAp !== "function"
    ) {
      renderSetupJoinStep(
        "Join the 'Aurora-Setup-XXXX' Wi-Fi network in your phone's Wi-Fi Settings, then return to this app.",
        true,
      );
      return;
    }

    try {
      const res = await NativePlugin.connectToSetupAp({
        ssidPrefix: SETUP_AP_PREFIX,
      });
      if (res && res.connected) {
        setupBoundToSoftAp = true;
        // Give DHCP/routing ~700ms to settle before querying 192.168.4.1
        for (let i = 0; i < 6; i++) {
          const info = await fetchSetupPanelInfo(SETUP_AP_BASE, 1800);
          if (info) {
            stopSetupApBackgroundPoll();
            await enterSetupConfigureStage(info);
            return;
          }
          await new Promise((r) => setTimeout(r, 650));
        }
      }
      renderSetupJoinStep(
        "Could not auto-join Aurora-Setup. Tap 'Open Wi-Fi Settings', select 'Aurora-Setup-XXXX', and return here.",
        true,
      );
    } catch (err) {
      const msg =
        (err && err.message) ||
        "Tap 'Open Wi-Fi Settings', join 'Aurora-Setup-XXXX', and return to this app.";
      renderSetupJoinStep(msg, true);
    }
  }

  async function enterSetupConfigureStage(prefetchedInfo) {
    stopSetupApBackgroundPoll();
    setupStage = "configure";
    const pane = document.getElementById("app-pane-setup");
    if (!pane) return;

    const info =
      prefetchedInfo || (await fetchSetupPanelInfo(setupTargetBase, 3000)) || {};
    if (info.defaultHostname) setupDefaultHost = info.defaultHostname;
    if (info.deviceId) setupDeviceId = info.deviceId;
    if (info.apSsid) setupApSsid = info.apSsid;

    const initialName = info.panelName || "";
    const initialSsid = info.ssid || "";
    const initialHost = previewSetupHostname(initialName);

    pane.innerHTML = `
      <form id="app-wifi-setup-form" style="display: flex; flex-direction: column; gap: 12px;">
        <div class="app-section-bar">
          <span class="app-section-label">
            ${setupModeType === "reconfigure" ? "Update Panel Wi-Fi" : "Step 2 of 2 · Name & Wi-Fi"}
          </span>
          <span class="app-panel-chip">${escapeHtml(setupApSsid || (setupDeviceId ? `#${setupDeviceId}` : "Aurora"))}</span>
        </div>

        <div id="app-setup-error" class="app-alert error" hidden role="alert"></div>

        <div class="app-setup-card highlight">
          <div class="app-field">
            <label for="app-setup-name">Panel Name (Optional)</label>
            <input
              type="text"
              id="app-setup-name"
              class="app-text-input"
              maxlength="24"
              placeholder="e.g. Desk, Living Room, Studio"
              autocomplete="off"
              value="${escapeHtml(initialName)}"
            />
          </div>
          <div class="app-url-preview">
            <span>Panel address</span>
            <strong id="app-setup-url-preview">http://${escapeHtml(initialHost)}</strong>
          </div>
        </div>

        <div class="app-setup-card">
          <div class="app-section-bar">
            <span class="app-section-label">2.4 GHz Wi-Fi Networks</span>
            <button type="button" class="app-mini-btn" id="app-scan-wifi-btn">Refresh</button>
          </div>
          <div id="app-setup-net-list" class="app-net-list">
            <div style="font-size: 0.84rem; color: var(--text-muted);">Scanning nearby 2.4 GHz networks...</div>
          </div>

          <div class="app-field" style="margin-top: 4px">
            <label for="app-setup-ssid">Wi-Fi Network Name (SSID)</label>
            <input
              type="text"
              id="app-setup-ssid"
              class="app-text-input"
              required
              maxlength="32"
              placeholder="Tap a network above or type SSID"
              autocomplete="off"
              value="${escapeHtml(initialSsid)}"
            />
          </div>

          <div class="app-field">
            <label for="app-setup-pass">Password</label>
            <div class="app-pw-wrap">
              <input
                type="password"
                id="app-setup-pass"
                class="app-text-input"
                maxlength="64"
                placeholder="Leave blank for open network"
                autocomplete="off"
              />
              <button type="button" class="app-pw-toggle" id="app-pw-toggle-btn">Show</button>
            </div>
          </div>

          <div class="app-btn-row" style="margin-top: 4px">
            ${
              setupModeType === "new"
                ? '<button type="button" class="app-secondary-btn" id="app-setup-back-btn">Back</button>'
                : ""
            }
            <button type="submit" class="app-primary-btn" id="app-setup-save-btn">
              Save &amp; Connect
            </button>
          </div>
        </div>
      </form>
    `;

    const nameInp = document.getElementById("app-setup-name");
    const urlPrev = document.getElementById("app-setup-url-preview");
    nameInp.addEventListener("input", () => {
      urlPrev.textContent = `http://${previewSetupHostname(nameInp.value)}`;
    });

    const pwInp = document.getElementById("app-setup-pass");
    const pwBtn = document.getElementById("app-pw-toggle-btn");
    pwBtn.addEventListener("click", () => {
      const show = pwInp.type === "password";
      pwInp.type = show ? "text" : "password";
      pwBtn.textContent = show ? "Hide" : "Show";
    });

    const backBtn = document.getElementById("app-setup-back-btn");
    if (backBtn) {
      backBtn.addEventListener("click", async () => {
        await releaseSetupApConnection();
        startNewPanelSetupWizard();
      });
    }

    document
      .getElementById("app-scan-wifi-btn")
      .addEventListener("click", () => scanPanelWifiNetworks());
    document
      .getElementById("app-wifi-setup-form")
      .addEventListener("submit", onSubmitPanelWifi);

    scanPanelWifiNetworks();
  }

  function signalQualityText(rssi) {
    if (rssi >= -55) return "Excellent";
    if (rssi >= -67) return "Good";
    if (rssi >= -78) return "Fair";
    return "Weak";
  }

  async function scanPanelWifiNetworks() {
    const listEl = document.getElementById("app-setup-net-list");
    const btn = document.getElementById("app-scan-wifi-btn");
    if (!listEl || !btn) return;

    btn.disabled = true;
    btn.textContent = "Scanning...";
    listEl.innerHTML =
      '<div style="font-size: 0.84rem; color: var(--text-muted);">Scanning nearby 2.4 GHz networks...</div>';

    try {
      let data = null;
      for (let attempt = 0; attempt < 28; attempt++) {
        const ctrl = new AbortController();
        const t = setTimeout(() => ctrl.abort(), 3500);
        const res = await fetch(
          `${setupTargetBase}/api/wifi/scan?t=${Date.now()}`,
          { cache: "no-store", signal: ctrl.signal },
        ).finally(() => clearTimeout(t));
        const json = await res.json();
        if (res.status === 202 || json.scanning) {
          await new Promise((r) => setTimeout(r, 420));
          continue;
        }
        data = json;
        break;
      }

      if (!listEl.isConnected) return;
      if (!data || !Array.isArray(data.networks) || data.networks.length === 0) {
        listEl.innerHTML =
          '<div style="font-size: 0.84rem; color: var(--text-muted);">No networks found. Enter your 2.4 GHz SSID manually below.</div>';
      } else {
        listEl.innerHTML = "";
        data.networks.forEach((net) => {
          const row = document.createElement("button");
          row.type = "button";
          row.className = "app-net-item";
          const lock = net.open ? "Open" : "Secured";
          row.innerHTML = `<span class="app-net-ssid">${escapeHtml(net.ssid)}</span><span class="app-net-meta">${signalQualityText(net.rssi)} &middot; ${lock}</span>`;
          row.addEventListener("click", () => {
            listEl
              .querySelectorAll(".app-net-item")
              .forEach((el) => el.classList.remove("selected"));
            row.classList.add("selected");
            const ssidInp = document.getElementById("app-setup-ssid");
            const passInp = document.getElementById("app-setup-pass");
            if (ssidInp) ssidInp.value = net.ssid;
            if (passInp && !net.open) passInp.focus();
          });
          listEl.appendChild(row);
        });
      }
    } catch (_) {
      if (listEl.isConnected) {
        listEl.innerHTML =
          '<div style="font-size: 0.84rem; color: var(--text-muted);">Could not scan networks. Enter your SSID manually below.</div>';
      }
    } finally {
      if (btn.isConnected) {
        btn.disabled = false;
        btn.textContent = "Refresh";
      }
    }
  }

  function renderSetupProgress(title, message) {
    const pane = document.getElementById("app-pane-setup");
    if (!pane) return;
    pane.innerHTML = `
      <div class="app-setup-card highlight app-progress-box" role="status" aria-live="polite">
        <div class="app-spinner lg" aria-hidden="true"></div>
        <h2 class="app-progress-title" id="app-progress-title">${escapeHtml(title)}</h2>
        <p class="app-progress-msg" id="app-progress-msg">${escapeHtml(message)}</p>
      </div>
    `;
  }

  async function onSubmitPanelWifi(e) {
    e.preventDefault();
    const nameInp = document.getElementById("app-setup-name");
    const ssidInp = document.getElementById("app-setup-ssid");
    const passInp = document.getElementById("app-setup-pass");
    const errBox = document.getElementById("app-setup-error");
    if (!ssidInp) return;

    const ssid = ssidInp.value.trim();
    const password = passInp ? passInp.value : "";
    const panelName = nameInp ? nameInp.value.trim() : "";
    if (!ssid) return;

    const targetHost = previewSetupHostname(panelName);
    if (errBox) errBox.hidden = true;

    setupStage = "verifying";
    renderSetupProgress(
      "Verifying Wi-Fi...",
      `Testing connection to "${ssid}" and checking http://${targetHost}...`,
    );

    try {
      const ctrl = new AbortController();
      const t = setTimeout(() => ctrl.abort(), 6000);
      const res = await fetch(`${setupTargetBase}/api/wifi/save`, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ ssid, password, panelName }),
        signal: ctrl.signal,
      }).finally(() => clearTimeout(t));
      const data = await res.json();

      if (res.status === 409 || data.conflict) {
        await reopenConfigureWithError(
          { panelName, ssid, password },
          data.error ||
            `http://${data.hostname || targetHost} is already in use on your network. Choose a different Panel Name.`,
        );
        return;
      }

      if (res.status === 202 || data.status === "verifying") {
        await pollSetupSaveVerification(
          { panelName, ssid, password },
          data.hostname || targetHost,
        );
        return;
      }

      if (!res.ok) {
        throw new Error(data.error || "Failed to save Wi-Fi credentials");
      }

      await completeOnboardingHandoff({
        ssid,
        panelName,
        deviceId: data.deviceId || setupDeviceId,
        hostname: data.hostname || targetHost,
        ip: data.ip || "",
      });
    } catch (err) {
      await reopenConfigureWithError(
        { panelName, ssid, password },
        `Could not save Wi-Fi settings: ${err.message || "Connection lost"}`,
      );
    }
  }

  async function reopenConfigureWithError(formValues, errorMessage) {
    await enterSetupConfigureStage({
      panelName: formValues.panelName,
      ssid: formValues.ssid,
      deviceId: setupDeviceId,
      apSsid: setupApSsid,
      defaultHostname: setupDefaultHost,
    });
    const passInp = document.getElementById("app-setup-pass");
    if (passInp && formValues.password) passInp.value = formValues.password;
    const errBox = document.getElementById("app-setup-error");
    if (errBox) {
      errBox.textContent = errorMessage;
      errBox.hidden = false;
    }
  }

  async function pollSetupSaveVerification(formValues, targetHost) {
    const deadline = Date.now() + 22000;
    while (Date.now() < deadline) {
      await new Promise((r) => setTimeout(r, 650));
      try {
        const ctrl = new AbortController();
        const t = setTimeout(() => ctrl.abort(), 2500);
        const res = await fetch(
          `${setupTargetBase}/api/wifi/save-status?t=${Date.now()}`,
          { cache: "no-store", signal: ctrl.signal },
        ).finally(() => clearTimeout(t));
        if (!res.ok) continue;
        const data = await res.json();

        if (data.status === "verifying") {
          const msgEl = document.getElementById("app-progress-msg");
          if (msgEl && data.message) msgEl.textContent = data.message;
          continue;
        }
        if (data.status === "conflict") {
          await reopenConfigureWithError(
            formValues,
            data.message ||
              `http://${data.hostname || targetHost} is already in use. Choose a different Panel Name.`,
          );
          return;
        }
        if (data.status === "wifi_failed") {
          await reopenConfigureWithError(
            formValues,
            data.message ||
              `Could not connect to "${formValues.ssid}". Check your Wi-Fi password and try again.`,
          );
          return;
        }
        if (data.status === "ok") {
          await completeOnboardingHandoff({
            ssid: formValues.ssid,
            panelName: data.panelName || formValues.panelName,
            deviceId: data.deviceId || setupDeviceId,
            hostname: data.hostname || targetHost,
            ip: data.ip || "",
          });
          return;
        }
      } catch (_) {
        // SoftAP channel hop during STA verification can briefly drop 1-2 polls
      }
    }

    // Timeout waiting on SoftAP -> still try handoff back to home Wi-Fi in case panel already rebooted onto LAN
    await completeOnboardingHandoff({
      ssid: formValues.ssid,
      panelName: formValues.panelName,
      deviceId: setupDeviceId,
      hostname: targetHost,
      ip: "",
    });
  }

  async function completeOnboardingHandoff(result) {
    setupStage = "handoff";
    renderSetupProgress(
      "Panel Connected! Rejoining Wi-Fi...",
      `Switching your phone back to "${result.ssid}" and connecting to your panel...`,
    );

    // 1. Release SoftAP network binding so phone automatically reconnects to home Wi-Fi
    await releaseSetupApConnection();

    // 2. Save panel record immediately
    const saved = upsertPanelRecord({
      deviceId: result.deviceId,
      panelName: result.panelName,
      hostname: result.hostname,
      ip: result.ip,
      online: true,
    });

    // 3. Wait ~3.5s for ESP32 reboot + phone home Wi-Fi reconnect, then probe LAN IP / hostname / mDNS
    await new Promise((r) => setTimeout(r, 3400));

    const candidates = [];
    if (result.ip && result.ip !== "0.0.0.0" && result.ip !== "192.168.4.1") {
      candidates.push(`http://${result.ip}`);
    }
    if (result.hostname) {
      candidates.push(`http://${result.hostname}`);
    }

    let connectedBase = "";
    for (let attempt = 0; attempt < 18; attempt++) {
      for (const base of candidates) {
        const ping = await rawPingBase(base, 1700);
        if (ping && !ping.setupMode) {
          if (
            !result.deviceId ||
            !ping.deviceId ||
            ping.deviceId === result.deviceId
          ) {
            const updated = upsertPanelRecord({
              deviceId: ping.deviceId || result.deviceId,
              panelName: ping.panelName || result.panelName,
              hostname: ping.hostname || result.hostname,
              ip: ping.ip || result.ip,
              chip: ping.chip,
              online: true,
            });
            connectedBase = updated
              ? preferredBaseForPanel(updated)
              : ping.probedBase;
            break;
          }
        }
      }
      if (connectedBase) break;

      // Also try quick mDNS scan every 4th attempt in case DHCP assigned a fresh IP
      if (
        attempt % 4 === 3 &&
        NativePlugin &&
        typeof NativePlugin.discoverPanels === "function"
      ) {
        try {
          const mdns = await NativePlugin.discoverPanels({ timeoutMs: 1800 });
          if (mdns && Array.isArray(mdns.panels)) {
            mdns.forEach((svc) => {
              if (svc.ip) {
                const u = `http://${svc.ip}`;
                if (!candidates.includes(u)) candidates.unshift(u);
              }
            });
          }
        } catch (_) {}
      }
      await new Promise((r) => setTimeout(r, 1200));
    }

    const finalBase =
      connectedBase || (saved ? preferredBaseForPanel(saved) : candidates[0] || "");
    if (finalBase) {
      bridge.setApiBase(finalBase, { forceReload: true });
    }
    updateHeaderPanelPill();
    await closeAppModal();
  }

  // --- Live Event Sync with Main Dashboard ---
  window.addEventListener("aurora:connection", (e) => {
    lastStatusConnected = !!(e.detail && e.detail.connected);
    updateHeaderPanelPill();
  });

  window.addEventListener("aurora:status", (e) => {
    const data = e.detail && e.detail.data;
    if (!data) return;
    lastStatusConnected = true;
    upsertPanelRecord({
      deviceId: data.deviceId,
      panelName: data.panelName,
      hostname: data.hostname,
      ip: data.ip,
      chip: data.chip,
      online: true,
    });
    updateHeaderPanelPill();
  });

  window.addEventListener("aurora:panel-changed", () => {
    updateHeaderPanelPill();
  });

  // --- Initialize App Shell ---
  enhanceExistingUiChrome();
  updateHeaderPanelPill();

  // Auto-discover panels on launch; if no panel is saved/found, prompt the Panels & Setup modal
  (async () => {
    const initialBase = bridge.getApiBase();
    if (!initialBase) {
      await discoverPanelsOnLan(false);
      if (!bridge.getApiBase()) {
        openAppModal("panels");
      }
    } else {
      // Background refresh discovery so multi-panel list & DHCP IP updates stay fresh
      discoverPanelsOnLan(false);
    }
  })();
})();
