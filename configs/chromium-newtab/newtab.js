function updateClock() {
  const now = new Date();
  const hh = String(now.getHours()).padStart(2, "0");
  const mm = String(now.getMinutes()).padStart(2, "0");
  document.getElementById("clock").textContent = `${hh}:${mm}`;
  document.getElementById("date").textContent = now.toLocaleDateString(undefined, {
    weekday: "long",
    day: "numeric",
    month: "long",
    year: "numeric"
  });
}

updateClock();
setInterval(updateClock, 1000);

// DuckDuckGo search bar (or direct URL navigation)
document.getElementById("search-form").addEventListener("submit", (e) => {
  e.preventDefault();
  const q = document.getElementById("search-input").value.trim();
  if (!q) return;
  if (/^https?:\/\//i.test(q)) {
    window.location.href = q;
  } else if (/^[a-z0-9-]+(\.[a-z]{2,})(\/.*)?$/i.test(q) && !q.includes(" ")) {
    window.location.href = "https://" + q;
  } else {
    window.location.href = "https://duckduckgo.com/?q=" + encodeURIComponent(q);
  }
});

function faviconUrl(pageUrl) {
  try {
    const url = new URL(chrome.runtime.getURL("/_favicon/"));
    url.searchParams.set("pageUrl", pageUrl);
    url.searchParams.set("size", "64");
    return url.toString();
  } catch {
    return "";
  }
}

function shortTitle(site) {
  if (site.title && site.title.trim()) {
    return site.title.split(/[-|—:]/)[0].trim().slice(0, 18) || site.title.slice(0, 18);
  }
  try {
    return new URL(site.url).hostname.replace(/^www\./, "");
  } catch {
    return site.url;
  }
}

function hostKey(url) {
  try {
    return new URL(url).origin;
  } catch {
    return url;
  }
}

async function loadState() {
  return new Promise((resolve) => {
    chrome.storage.local.get({ pinned: [], hidden: [] }, resolve);
  });
}

async function saveState(state) {
  return new Promise((resolve) => {
    chrome.storage.local.set(state, resolve);
  });
}

async function getTopSites() {
  return new Promise((resolve) => {
    if (!chrome.topSites) return resolve([]);
    chrome.topSites.get((sites) => resolve(sites || []));
  });
}

async function renderSites() {
  const grid = document.getElementById("sites-grid");
  grid.innerHTML = "";

  const state = await loadState();
  const topSites = await getTopSites();
  const hiddenSet = new Set(state.hidden || []);
  const seen = new Set();
  const items = [];

  for (const p of state.pinned || []) {
    const k = hostKey(p.url);
    if (!seen.has(k)) {
      seen.add(k);
      items.push({ ...p, isPinned: true });
    }
  }

  for (const t of topSites) {
    const k = hostKey(t.url);
    if (!hiddenSet.has(k) && !seen.has(k)) {
      seen.add(k);
      items.push({ title: t.title, url: t.url, isPinned: false });
    }
    if (items.length >= 11) break;
  }

  for (const site of items) {
    const card = document.createElement("a");
    card.className = "site-card";
    card.href = site.url;
    card.title = site.title || site.url;

    const iconWrap = document.createElement("div");
    iconWrap.className = "site-icon-wrap";

    const img = document.createElement("img");
    img.src = faviconUrl(site.url);
    img.alt = "";
    img.onerror = () => {
      img.remove();
      iconWrap.textContent = (shortTitle(site)[0] || "?").toUpperCase();
    };
    iconWrap.appendChild(img);

    const title = document.createElement("div");
    title.className = "site-title";
    title.textContent = shortTitle(site);

    const removeBtn = document.createElement("button");
    removeBtn.className = "site-remove";
    removeBtn.type = "button";
    removeBtn.textContent = "×";
    removeBtn.title = site.isPinned ? "Unpin" : "Hide";
    removeBtn.addEventListener("click", async (e) => {
      e.preventDefault();
      e.stopPropagation();
      const s = await loadState();
      const k = hostKey(site.url);
      if (site.isPinned) {
        s.pinned = (s.pinned || []).filter((p) => hostKey(p.url) !== k);
      } else {
        s.hidden = Array.from(new Set([...(s.hidden || []), k]));
      }
      await saveState(s);
      renderSites();
    });

    card.appendChild(removeBtn);
    card.appendChild(iconWrap);
    card.appendChild(title);
    grid.appendChild(card);
  }

  // "+ Pin" button
  const addCard = document.createElement("button");
  addCard.type = "button";
  addCard.className = "site-card add-card";
  addCard.innerHTML = `<div class="site-icon-wrap">+</div><div class="site-title">Add Shortcut</div>`;
  addCard.addEventListener("click", () => {
    document.getElementById("pin-title").value = "";
    document.getElementById("pin-url").value = "";
    document.getElementById("modal").classList.remove("hidden");
    document.getElementById("pin-title").focus();
  });
  grid.appendChild(addCard);
}

document.getElementById("pin-cancel").addEventListener("click", () => {
  document.getElementById("modal").classList.add("hidden");
});

document.getElementById("pin-save").addEventListener("click", async () => {
  const title = document.getElementById("pin-title").value.trim();
  let url = document.getElementById("pin-url").value.trim();
  if (!url) return;
  if (!/^https?:\/\//i.test(url)) url = "https://" + url;
  const s = await loadState();
  const k = hostKey(url);
  s.hidden = (s.hidden || []).filter((h) => h !== k);
  s.pinned = [...(s.pinned || []).filter((p) => hostKey(p.url) !== k), { title: title || url, url }];
  await saveState(s);
  document.getElementById("modal").classList.add("hidden");
  renderSites();
});

renderSites();
