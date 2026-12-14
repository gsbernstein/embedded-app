const SOL_SERVICE_UUID = "db65598c-04b1-469f-833f-517f285db256";
const MGMT_CHARACTERISTIC_UUID = "611f68af-5ffe-4944-9b8f-ef6773326269";
const STORAGE_KEY = "solreader.manager.keys.v1";

const FRAME_TEXT = 0x01;
const FRAME_BINARY = 0x02;

const els = {
    connBadge: document.getElementById("conn-badge"),
    disconnectBtn: document.getElementById("disconnect-btn"),
    compatBanner: document.getElementById("compat-banner"),
    toast: document.getElementById("toast"),
    firmwarePill: document.getElementById("firmware-pill"),
    connectUsbBtn: document.getElementById("connect-usb-btn"),
    connectBleBtn: document.getElementById("connect-ble-btn"),
    usbFilterToggle: document.getElementById("usb-filter-toggle"),
    deviceInfoBox: document.getElementById("device-info-box"),
    infoSerial: document.getElementById("info-serial"),
    infoVersion: document.getElementById("info-version"),
    infoGit: document.getElementById("info-git"),
    infoFree: document.getElementById("info-free"),
    localKeyPill: document.getElementById("local-key-pill"),
    usbPairingSection: document.getElementById("usb-pairing-section"),
    pairingUsbHint: document.getElementById("pairing-usb-hint"),
    pairLabelInput: document.getElementById("pair-label-input"),
    pairBrowserBtn: document.getElementById("pair-browser-btn"),
    refreshPairedBtn: document.getElementById("refresh-paired-btn"),
    pairedList: document.getElementById("paired-list"),
    localKeyFingerprint: document.getElementById("local-key-fingerprint"),
    copyKeyBtn: document.getElementById("copy-key-btn"),
    clearKeysBtn: document.getElementById("clear-keys-btn"),
    importKeyInput: document.getElementById("import-key-input"),
    importKeyBtn: document.getElementById("import-key-btn"),
    shotCount: document.getElementById("shot-count"),
    captureBtn: document.getElementById("capture-btn"),
    refreshShotsBtn: document.getElementById("refresh-shots-btn"),
    loadAllBtn: document.getElementById("load-all-btn"),
    downloadAllBtn: document.getElementById("download-all-btn"),
    deleteAllBtn: document.getElementById("delete-all-btn"),
    transferBar: document.getElementById("transfer-bar"),
    transferLabel: document.getElementById("transfer-label"),
    transferFill: document.getElementById("transfer-fill"),
    galleryEmpty: document.getElementById("gallery-empty"),
    galleryGrid: document.getElementById("gallery-grid"),
    lightbox: document.getElementById("lightbox"),
    lightboxBackdrop: document.querySelector(".lightbox-backdrop"),
    lightboxClose: document.getElementById("lightbox-close"),
    lightboxTitle: document.getElementById("lightbox-title"),
    lightboxMeta: document.getElementById("lightbox-meta"),
    lightboxImg: document.getElementById("lightbox-img"),
    lightboxCopy: document.getElementById("lightbox-copy"),
    lightboxDownload: document.getElementById("lightbox-download"),
    lightboxDelete: document.getElementById("lightbox-delete"),
};

const state = {
    mode: null, // "usb" | "ble" | null
    transport: null,
    connecting: false,
    shots: [], // { name, size, url, blob, loading, error }
    lightboxShot: null,
    zoom: 2,
    toastTimer: null,
    autoLoadToken: 0,
    downloadingAll: false,
};

function showToast(message, isError = false) {
    els.toast.textContent = message;
    els.toast.classList.toggle("toast-error", isError);
    els.toast.classList.remove("hidden");
    clearTimeout(state.toastTimer);
    state.toastTimer = setTimeout(() => els.toast.classList.add("hidden"), 4000);
}

function loadKeys() {
    try {
        const parsed = JSON.parse(localStorage.getItem(STORAGE_KEY) || "[]");
        return Array.isArray(parsed) ? parsed.filter((k) => k && typeof k.key === "string") : [];
    } catch {
        return [];
    }
}

function saveKeys(keys) {
    localStorage.setItem(STORAGE_KEY, JSON.stringify(keys));
    renderKeyStatus();
}

function addOrUpdateLocalKey(label, hexKey) {
    const cleanHex = hexKey.trim().toLowerCase();
    const keys = loadKeys().filter((k) => k.key !== cleanHex);
    keys.unshift({ label: label || "web-browser", key: cleanHex });
    saveKeys(keys.slice(0, 8));
}

function getOrCreatePrimaryKey(label) {
    const keys = loadKeys();
    if (keys.length > 0) {
        return keys[0];
    }
    const bytes = new Uint8Array(32);
    crypto.getRandomValues(bytes);
    const hex = Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");
    const entry = { label: label || "web-browser", key: hex };
    saveKeys([entry]);
    return entry;
}

function renderKeyStatus() {
    const keys = loadKeys();
    if (keys.length === 0) {
        els.localKeyPill.textContent = "No local key";
        els.localKeyFingerprint.textContent = "None";
        els.copyKeyBtn.disabled = true;
    } else {
        const primary = keys[0];
        els.localKeyPill.textContent = `${keys.length} key${keys.length > 1 ? "s" : ""} saved`;
        els.localKeyFingerprint.textContent = `${primary.label} (${primary.key.slice(0, 8)}…)`;
        els.copyKeyBtn.disabled = false;
    }
}

function isValidHexKey(hex) {
    const clean = hex.trim();
    return /^[0-9a-fA-F]{32,128}$/.test(clean) && clean.length % 2 === 0;
}

async function hmacSha256Hex(keyString, message) {
    const encoder = new TextEncoder();
    const cryptoKey = await crypto.subtle.importKey(
        "raw",
        encoder.encode(keyString),
        { name: "HMAC", hash: "SHA-256" },
        false,
        ["sign"]
    );
    const sig = await crypto.subtle.sign("HMAC", cryptoKey, encoder.encode(message));
    return Array.from(new Uint8Array(sig), (b) => b.toString(16).padStart(2, "0")).join("");
}

async function sha256Hex(bytes) {
    const digest = await crypto.subtle.digest("SHA-256", bytes);
    return Array.from(new Uint8Array(digest), (b) => b.toString(16).padStart(2, "0")).join("");
}

function decodeBase64(b64) {
    const bin = atob(b64);
    const out = new Uint8Array(bin.length);
    for (let i = 0; i < bin.length; i++) {
        out[i] = bin.charCodeAt(i);
    }
    return out;
}

function formatBytes(bytes) {
    if (!Number.isFinite(bytes)) return "—";
    if (bytes < 1024) return `${bytes} B`;
    return `${(bytes / 1024).toFixed(1)} KB`;
}

function formatShotSubtitle(shot) {
    const m = /^(?:shot-\d+-)?(\d{4})(\d{2})(\d{2})-(\d{2})(\d{2})(\d{2})(?:-(\d+))?\.png$/.exec(shot.name);
    if (m) {
        const dt = new Date(
            Number(m[1]),
            Number(m[2]) - 1,
            Number(m[3]),
            Number(m[4]),
            Number(m[5]),
            Number(m[6])
        );
        const dateLabel = dt.toLocaleString(undefined, {
            month: "short",
            day: "numeric",
            year: "numeric",
            hour: "numeric",
            minute: "2-digit",
            second: "2-digit",
        });
        const suffix = m[7] ? ` (#${Number(m[7]) + 1})` : "";
        return `${dateLabel}${suffix} · ${formatBytes(shot.size)}`;
    }
    return formatBytes(shot.size);
}

class UsbTransport {
    constructor(port) {
        this.port = port;
        this.reader = null;
        this.writer = null;
        this.readLoopDone = null;
        this.queue = Promise.resolve();
        this.lineHandler = null;
        this.abortHandler = null;
        this.buffer = "";
        this.closed = false;
    }

    async open() {
        await this.port.open({ baudRate: 115200 });
        this.writer = this.port.writable.getWriter();
        this.reader = this.port.readable.getReader();
        this.readLoopDone = this.readLoop();
        await this.sendCommand("CONNECT", (line) => (line === "CONNECT" ? true : undefined), 1500);
    }

    async readLoop() {
        const decoder = new TextDecoder();
        try {
            while (true) {
                const { value, done } = await this.reader.read();
                if (done) break;
                this.buffer += decoder.decode(value, { stream: true });
                let nlIdx;
                while ((nlIdx = this.buffer.indexOf("\n")) !== -1) {
                    const line = this.buffer.slice(0, nlIdx).replace(/\r$/, "");
                    this.buffer = this.buffer.slice(nlIdx + 1);
                    if (this.lineHandler) {
                        this.lineHandler(line);
                    }
                }
            }
        } catch (err) {
            if (!this.closed) {
                console.warn("USB read loop ended:", err);
                if (this.abortHandler) this.abortHandler(new Error("USB connection lost"));
                handleTransportLost(this);
            }
        }
    }

    async sendRawLine(cmd) {
        const encoded = new TextEncoder().encode(`${cmd}\n`);
        await this.writer.write(encoded);
    }

    sendCommand(cmd, matcher, timeoutMs = 5000) {
        const run = async () => {
            if (this.closed) throw new Error("USB connection closed");
            return new Promise((resolve, reject) => {
                const cleanup = () => {
                    clearTimeout(timer);
                    this.lineHandler = null;
                    this.abortHandler = null;
                };
                const timer = setTimeout(() => {
                    cleanup();
                    reject(new Error(`Timeout waiting for ${cmd}`));
                }, timeoutMs);
                this.abortHandler = (err) => {
                    cleanup();
                    reject(err);
                };
                this.lineHandler = (line) => {
                    try {
                        const result = matcher(line);
                        if (result !== undefined) {
                            cleanup();
                            resolve(result);
                        }
                    } catch (err) {
                        cleanup();
                        reject(err);
                    }
                };
                this.sendRawLine(cmd).catch((err) => {
                    cleanup();
                    reject(err);
                });
            });
        };
        const next = this.queue.then(run, run);
        this.queue = next.catch(() => {});
        return next;
    }

    async getDeviceInfo() {
        const info = { serial: "—", version: "—", git: "—", freeSpace: "—" };
        const devLine = await this.sendCommand("DEVICE_INFO", (l) =>
            l.startsWith("DEVICE_INFO ") ? l : undefined
        );
        for (const pair of devLine.slice("DEVICE_INFO ".length).split(";")) {
            const [k, v] = pair.split(",");
            if (k === "SERIAL_NUMBER") info.serial = v;
            if (k === "FREE_SPACE") info.freeSpace = v;
        }
        const verLine = await this.sendCommand("VERSION", (l) =>
            l.startsWith("VERSION ") ? l : undefined
        );
        for (const pair of verLine.slice("VERSION ".length).split(";")) {
            const [k, v] = pair.split(",");
            if (k === "SEMVER") info.version = v;
            if (k === "GIT") info.git = v;
        }
        return info;
    }

    async listPaired() {
        const line = await this.sendCommand("PAIRED", (l) =>
            l.startsWith("PAIRED") ? l : undefined
        );
        const rest = line.slice("PAIRED".length).trim();
        return rest ? rest.split(",").filter(Boolean) : [];
    }

    async pair(label, hexKey) {
        const line = await this.sendCommand(`PAIR ${label} ${hexKey}`, (l) =>
            l.startsWith("PAIR ") ? l : undefined
        );
        if (!line.startsWith("PAIR OK")) {
            throw new Error(line.replace(/^PAIR ERROR\s*/, "") || "Pair failed");
        }
    }

    async unpair(label) {
        const line = await this.sendCommand(`UNPAIR ${label}`, (l) =>
            l.startsWith("UNPAIR ") ? l : undefined
        );
        if (!line.startsWith("UNPAIR OK")) {
            throw new Error("Unpair failed");
        }
    }

    async listScreenshots() {
        const line = await this.sendCommand("SCREENSHOTS LIST", (l) =>
            l.startsWith("SCREENSHOTS LIST") ? l : undefined
        );
        const rest = line.slice("SCREENSHOTS LIST".length).trim();
        if (!rest) return [];
        return rest
            .split(/\s+/)
            .map((token) => {
                const idx = token.lastIndexOf(":");
                return {
                    name: idx > 0 ? token.slice(0, idx) : token,
                    size: idx > 0 ? Number(token.slice(idx + 1)) || 0 : 0,
                };
            })
            .filter((item) => item.name.endsWith(".png"));
    }

    async getScreenshot(name, onProgress) {
        let expectedSize = 0;
        let expectedSha = "";
        const chunks = [];
        let received = 0;

        await this.sendCommand(
            `SCREENSHOTS GET ${name}`,
            (line) => {
                if (line.startsWith("SCREENSHOTS GET ERROR ")) {
                    throw new Error(line.slice("SCREENSHOTS GET ERROR ".length));
                }
                if (line.startsWith("SCREENSHOTS DATA_START ")) {
                    const parts = line.split(" ");
                    if (parts[2] !== name) {
                        return undefined;
                    }
                    expectedSize = Number(parts[3]) || 0;
                    expectedSha = parts[4] || "";
                    return undefined;
                }
                if (line.startsWith("SCREENSHOTS DATA ")) {
                    const decoded = decodeBase64(line.slice("SCREENSHOTS DATA ".length));
                    chunks.push(decoded);
                    received += decoded.length;
                    if (onProgress && expectedSize > 0) {
                        onProgress(Math.min(1, received / expectedSize));
                    }
                    return undefined;
                }
                if (line.startsWith("SCREENSHOTS DATA_END ")) {
                    const parts = line.split(" ");
                    if (parts[2] !== name) {
                        return undefined;
                    }
                    return true;
                }
                return undefined;
            },
            15000
        );

        const out = new Uint8Array(received);
        let offset = 0;
        for (const chunk of chunks) {
            out.set(chunk, offset);
            offset += chunk.length;
        }
        if (expectedSize && out.length !== expectedSize) {
            throw new Error(`Size mismatch (${out.length} vs ${expectedSize})`);
        }
        if (expectedSha) {
            const actualSha = await sha256Hex(out);
            if (actualSha !== expectedSha) {
                throw new Error("SHA-256 verification failed");
            }
        }
        return new Blob([out], { type: "image/png" });
    }

    async captureScreenshot() {
        const line = await this.sendCommand(
            "SCREENSHOTS CAPTURE",
            (l) => (l.startsWith("SCREENSHOTS CAPTURE ") ? l : undefined),
            10000
        );
        if (!line.startsWith("SCREENSHOTS CAPTURE OK ")) {
            throw new Error("Capture failed");
        }
        const parts = line.split(" ");
        return { name: parts[3], size: Number(parts[4]) || 0 };
    }

    async deleteScreenshot(name) {
        const line = await this.sendCommand(`SCREENSHOTS DEL ${name}`, (l) =>
            l.startsWith("SCREENSHOTS DEL ") ? l : undefined
        );
        if (!line.startsWith("SCREENSHOTS DEL OK ")) {
            throw new Error("Delete failed");
        }
    }

    async deleteAllScreenshots() {
        const line = await this.sendCommand("SCREENSHOTS CLEAR", (l) =>
            l.startsWith("SCREENSHOTS CLEAR ") ? l : undefined
        );
        if (!line.startsWith("SCREENSHOTS CLEAR OK ")) {
            throw new Error("Clear failed");
        }
    }

    async close() {
        this.closed = true;
        if (this.abortHandler) this.abortHandler(new Error("USB connection closed"));
        this.lineHandler = null;
        this.abortHandler = null;
        try {
            if (this.reader) {
                await this.reader.cancel();
                this.reader.releaseLock();
            }
        } catch {}
        try {
            if (this.writer) {
                this.writer.releaseLock();
            }
        } catch {}
        try {
            await this.port.close();
        } catch {}
    }
}

class BleTransport {
    constructor(device) {
        this.device = device;
        this.characteristic = null;
        this.queue = Promise.resolve();
        this.packetHandler = null;
        this.abortHandler = null;
        this.closed = false;
        this.onNotify = (event) => {
            const view = event.target.value;
            const bytes = new Uint8Array(view.buffer, view.byteOffset, view.byteLength);
            if (bytes.length === 0 || !this.packetHandler) return;
            this.packetHandler(bytes, view);
        };
        this.onDisconnected = () => {
            if (!this.closed) {
                this.closed = true;
                if (this.abortHandler) this.abortHandler(new Error("Bluetooth disconnected"));
                handleTransportLost(this);
            }
        };
    }

    async writeCommand(cmd) {
        const encoded = new TextEncoder().encode(cmd);
        if (typeof this.characteristic.writeValueWithResponse === "function") {
            await this.characteristic.writeValueWithResponse(encoded);
        } else {
            await this.characteristic.writeValue(encoded);
        }
    }

    async open(keys) {
        this.device.addEventListener("gattserverdisconnected", this.onDisconnected);
        const server = await this.device.gatt.connect();
        const service = await server.getPrimaryService(SOL_SERVICE_UUID);
        this.characteristic = await service.getCharacteristic(MGMT_CHARACTERISTIC_UUID);
        this.characteristic.addEventListener("characteristicvaluechanged", this.onNotify);
        await this.characteristic.startNotifications();

        if (!keys || keys.length === 0) {
            throw new Error("No browser pairing key saved. Connect via USB first or import a key.");
        }

        let authed = false;
        for (const entry of keys) {
            const nonceLine = await this.sendTextCommand("NONCE", (msg) =>
                msg.startsWith("NONCE ") ? msg : undefined
            );
            const nonce = nonceLine.slice("NONCE ".length).trim();
            const sig = await hmacSha256Hex(entry.key, `sol-manage:${nonce}`);
            const authResp = await this.sendTextCommand(`AUTH ${sig}`, (msg) =>
                msg.startsWith("AUTH ") ? msg : undefined
            );
            if (authResp === "AUTH OK") {
                authed = true;
                break;
            }
        }
        if (!authed) {
            throw new Error("Authentication failed. Pair this browser over USB first.");
        }
    }

    runSequential(fn) {
        const next = this.queue.then(fn, fn);
        this.queue = next.catch(() => {});
        return next;
    }

    sendTextCommand(cmd, textMatcher, timeoutMs = 8000) {
        return this.runSequential(async () => {
            if (this.closed) throw new Error("Bluetooth disconnected");
            return new Promise((resolve, reject) => {
                const cleanup = () => {
                    clearTimeout(timer);
                    this.packetHandler = null;
                    this.abortHandler = null;
                };
                const timer = setTimeout(() => {
                    cleanup();
                    reject(new Error(`Timeout waiting for ${cmd}`));
                }, timeoutMs);
                this.abortHandler = (err) => {
                    cleanup();
                    reject(err);
                };

                this.packetHandler = (bytes) => {
                    if (bytes[0] !== FRAME_TEXT) return;
                    const text = new TextDecoder().decode(bytes.subarray(1));
                    if (text.startsWith("ERR ")) {
                        cleanup();
                        reject(new Error(text.slice(4)));
                        return;
                    }
                    try {
                        const res = textMatcher(text);
                        if (res !== undefined) {
                            cleanup();
                            resolve(res);
                        }
                    } catch (err) {
                        cleanup();
                        reject(err);
                    }
                };

                this.writeCommand(cmd).catch((err) => {
                    cleanup();
                    reject(err);
                });
            });
        });
    }

    async getDeviceInfo() {
        const resp = await this.sendTextCommand("INFO", (msg) =>
            msg.startsWith("INFO ") ? msg : undefined
        );
        const parsed = JSON.parse(resp.slice("INFO ".length));
        return {
            serial: parsed.serial || "—",
            version: parsed.version || "—",
            git: parsed.git || "—",
            freeSpace: parsed.free_space || "—",
        };
    }

    async listScreenshots() {
        const items = [];
        await this.sendTextCommand("LIST", (msg) => {
            if (msg.startsWith("LIST_START ")) {
                return undefined;
            }
            if (msg.startsWith("LIST_ITEM ")) {
                const parts = msg.split(" ");
                items.push({ name: parts[1], size: Number(parts[2]) || 0 });
                return undefined;
            }
            if (msg === "LIST_END") {
                return items;
            }
            return undefined;
        });
        return items;
    }

    getScreenshot(name, onProgress) {
        return this.runSequential(async () => {
            if (this.closed) throw new Error("Bluetooth disconnected");
            let expectedSize = 0;
            let expectedSha = "";
            let buffer = null;
            let received = 0;

            const payload = await new Promise((resolve, reject) => {
                const cleanup = () => {
                    clearTimeout(timer);
                    this.packetHandler = null;
                    this.abortHandler = null;
                };
                const timer = setTimeout(() => {
                    cleanup();
                    reject(new Error(`Timeout downloading ${name}`));
                }, 20000);
                this.abortHandler = (err) => {
                    cleanup();
                    reject(err);
                };

                this.packetHandler = (bytes, view) => {
                    if (bytes[0] === FRAME_TEXT) {
                        const text = new TextDecoder().decode(bytes.subarray(1));
                        if (text.startsWith("ERR ")) {
                            cleanup();
                            reject(new Error(text.slice(4)));
                            return;
                        }
                        if (text.startsWith("DATA_START ")) {
                            const parts = text.split(" ");
                            if (parts[1] !== name) {
                                return;
                            }
                            expectedSize = Number(parts[2]) || 0;
                            expectedSha = parts[3] || "";
                            buffer = new Uint8Array(expectedSize);
                            return;
                        }
                        if (text.startsWith("DATA_END ")) {
                            const parts = text.split(" ");
                            if (!buffer || parts[1] !== name) {
                                return;
                            }
                            cleanup();
                            resolve({ buffer, expectedSize, expectedSha, received });
                        }
                        return;
                    }
                    if (bytes[0] === FRAME_BINARY && buffer && bytes.length >= 5) {
                        const offset = view.getUint32(1, true);
                        const chunk = bytes.subarray(5);
                        if (offset + chunk.length <= buffer.length) {
                            buffer.set(chunk, offset);
                            received += chunk.length;
                            if (onProgress && expectedSize > 0) {
                                onProgress(Math.min(1, received / expectedSize));
                            }
                        }
                    }
                };

                this.writeCommand(`GET ${name}`).catch((err) => {
                    cleanup();
                    reject(err);
                });
            });

            if (!payload.buffer) {
                throw new Error("Missing image payload");
            }
            if (payload.expectedSize && payload.received !== payload.expectedSize) {
                throw new Error(`Incomplete image (${payload.received} vs ${payload.expectedSize} bytes)`);
            }
            if (payload.expectedSha) {
                const actualSha = await sha256Hex(payload.buffer);
                if (actualSha !== payload.expectedSha) {
                    throw new Error("SHA-256 verification failed");
                }
            }
            return new Blob([payload.buffer], { type: "image/png" });
        });
    }

    async captureScreenshot() {
        const line = await this.sendTextCommand(
            "CAPTURE",
            (msg) => (msg.startsWith("CAPTURE OK ") ? msg : undefined),
            10000
        );
        const parts = line.split(" ");
        return { name: parts[2], size: Number(parts[3]) || 0 };
    }

    async deleteScreenshot(name) {
        await this.sendTextCommand(`DEL ${name}`, (msg) =>
            msg.startsWith("DEL OK ") ? true : undefined
        );
    }

    async deleteAllScreenshots() {
        await this.sendTextCommand("DEL_ALL", (msg) =>
            msg.startsWith("DEL_ALL OK ") ? true : undefined
        );
    }

    async close() {
        this.closed = true;
        this.packetHandler = null;
        try {
            if (this.characteristic) {
                this.characteristic.removeEventListener("characteristicvaluechanged", this.onNotify);
                await this.characteristic.stopNotifications();
            }
        } catch {}
        try {
            this.device.removeEventListener("gattserverdisconnected", this.onDisconnected);
            if (this.device.gatt.connected) {
                this.device.gatt.disconnect();
            }
        } catch {}
    }
}

function revokeShotUrls() {
    for (const shot of state.shots) {
        if (shot.url) URL.revokeObjectURL(shot.url);
    }
}

function setConnectionUI(mode) {
    state.mode = mode;
    const connected = mode !== null;
    els.disconnectBtn.classList.toggle("hidden", !connected);
    els.deviceInfoBox.classList.toggle("hidden", !connected);
    els.usbPairingSection.classList.toggle("hidden", mode !== "usb");
    els.pairingUsbHint.classList.toggle("hidden", mode === "usb");

    els.captureBtn.disabled = !connected;
    els.refreshShotsBtn.disabled = !connected;
    els.loadAllBtn.disabled = !connected;
    els.downloadAllBtn.disabled = !connected;
    els.deleteAllBtn.disabled = !connected;

    els.connBadge.classList.remove("badge-usb", "badge-ble");
    if (mode === "usb") {
        els.connBadge.textContent = "USB Connected";
        els.connBadge.classList.add("badge-usb");
    } else if (mode === "ble") {
        els.connBadge.textContent = "BLE Connected";
        els.connBadge.classList.add("badge-ble");
    } else {
        els.connBadge.textContent = "Disconnected";
        els.pairedList.innerHTML = "";
    }
}

function renderDeviceInfo(info) {
    els.infoSerial.textContent = info.serial || "—";
    els.infoVersion.textContent = info.version || "—";
    els.infoGit.textContent = info.git || "—";
    els.infoFree.textContent = info.freeSpace || "—";
}

function renderPairedList(labels) {
    els.pairedList.innerHTML = "";
    if (!labels || labels.length === 0) {
        const li = document.createElement("li");
        li.textContent = "No keys paired yet.";
        els.pairedList.appendChild(li);
        return;
    }
    for (const label of labels) {
        const li = document.createElement("li");
        const span = document.createElement("span");
        span.textContent = label;
        const btn = document.createElement("button");
        btn.type = "button";
        btn.className = "btn btn-danger-ghost btn-xs";
        btn.textContent = "Unpair";
        btn.addEventListener("click", async () => {
            try {
                await state.transport.unpair(label);
                renderPairedList(await state.transport.listPaired());
                showToast(`Unpaired ${label}`);
            } catch (err) {
                showToast(err.message, true);
            }
        });
        li.append(span, btn);
        els.pairedList.appendChild(li);
    }
}

function renderGallery() {
    els.shotCount.textContent = String(state.shots.length);
    els.galleryGrid.innerHTML = "";
    els.galleryEmpty.classList.toggle("hidden", state.shots.length > 0);
    if (state.shots.length === 0) {
        els.galleryEmpty.textContent = state.mode
            ? "No screenshots stored on glasses yet. Press Left + Right on your PageTurner or click Take Screenshot."
            : "Connect your Sol Reader via USB or Bluetooth to browse saved screenshots.";
        return;
    }

    for (const shot of state.shots) {
        const card = document.createElement("article");
        card.className = "shot-card";

        const preview = document.createElement("div");
        preview.className = "shot-preview";
        if (shot.url) {
            const img = document.createElement("img");
            img.src = shot.url;
            img.alt = shot.name;
            preview.appendChild(img);
            preview.addEventListener("click", () => openLightbox(shot));
        } else {
            const ph = document.createElement("div");
            ph.className = "shot-placeholder";
            ph.textContent = shot.loading ? "Loading…" : shot.error ? `Error: ${shot.error}` : "Click to load";
            preview.appendChild(ph);
            preview.addEventListener("click", async () => {
                await loadSingleShot(shot);
                if (shot.url) openLightbox(shot);
            });
        }

        const body = document.createElement("div");
        body.className = "shot-body";

        const title = document.createElement("div");
        title.className = "shot-title";
        title.textContent = shot.name;

        const meta = document.createElement("div");
        meta.className = "shot-meta";
        meta.textContent = formatShotSubtitle(shot);

        const actions = document.createElement("div");
        actions.className = "shot-actions";

        const viewBtn = document.createElement("button");
        viewBtn.type = "button";
        viewBtn.className = "btn btn-secondary btn-xs";
        viewBtn.textContent = shot.url ? "View" : "Load";
        viewBtn.addEventListener("click", async () => {
            if (!shot.url) {
                await loadSingleShot(shot);
            }
            if (shot.url) openLightbox(shot);
        });

        const dlBtn = document.createElement("button");
        dlBtn.type = "button";
        dlBtn.className = "btn btn-secondary btn-xs";
        dlBtn.textContent = "Download";
        dlBtn.addEventListener("click", async () => {
            if (!shot.blob) await loadSingleShot(shot);
            if (shot.blob) downloadBlob(shot.blob, shot.name);
        });

        const delBtn = document.createElement("button");
        delBtn.type = "button";
        delBtn.className = "btn btn-danger-ghost btn-xs";
        delBtn.textContent = "Delete";
        delBtn.addEventListener("click", () => deleteSingleShot(shot));

        actions.append(viewBtn, dlBtn, delBtn);
        body.append(title, meta, actions);
        card.append(preview, body);
        els.galleryGrid.appendChild(card);
    }
}

async function loadSingleShot(shot) {
    if (!state.transport || shot.loading) return;
    shot.loading = true;
    shot.error = null;
    renderGallery();
    els.transferBar.classList.remove("hidden");
    els.transferLabel.textContent = `Fetching ${shot.name}…`;
    els.transferFill.style.width = "0%";
    try {
        const blob = await state.transport.getScreenshot(shot.name, (pct) => {
            els.transferFill.style.width = `${Math.round(pct * 100)}%`;
        });
        if (shot.url) URL.revokeObjectURL(shot.url);
        shot.blob = blob;
        shot.url = URL.createObjectURL(blob);
    } catch (err) {
        shot.error = err.message;
        showToast(`Failed loading ${shot.name}: ${err.message}`, true);
    } finally {
        shot.loading = false;
        els.transferBar.classList.add("hidden");
        renderGallery();
    }
}

async function loadAllShotsSequentially() {
    const token = ++state.autoLoadToken;
    for (const shot of state.shots) {
        if (token !== state.autoLoadToken || !state.transport) return;
        if (!shot.url) {
            await loadSingleShot(shot);
        }
    }
}

// --- Minimal store-only ZIP builder (no external dependency) ---
// PNG payloads are already compressed, so ZIP "store" mode is the right
// tradeoff: tiny code, no JSZip, works offline when served from the device.

const crc32Table = (() => {
    const table = new Uint32Array(256);
    for (let i = 0; i < 256; i++) {
        let c = i;
        for (let k = 0; k < 8; k++) {
            c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
        }
        table[i] = c >>> 0;
    }
    return table;
})();

function crc32(bytes) {
    let c = 0xffffffff;
    for (let i = 0; i < bytes.length; i++) {
        c = crc32Table[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
    }
    return (c ^ 0xffffffff) >>> 0;
}

function buildStoreZip(entries) {
    // entries: [{ name, data: Uint8Array }]
    const encoder = new TextEncoder();
    const now = new Date();
    const dosTime = (now.getHours() << 11) | (now.getMinutes() << 5) | (Math.floor(now.getSeconds() / 2));
    const dosDate = ((Math.max(0, now.getFullYear() - 1980)) << 9) | ((now.getMonth() + 1) << 5) | now.getDate();

    const chunks = [];
    const centralParts = [];
    let offset = 0;

    for (const entry of entries) {
        const nameBytes = encoder.encode(entry.name);
        const data = entry.data;
        const sum = crc32(data);

        const local = new DataView(new ArrayBuffer(30));
        local.setUint32(0, 0x04034b50, true); // local file header signature
        local.setUint16(4, 20, true); // version needed to extract
        local.setUint16(6, 0x0800, true); // flag: UTF-8 filenames
        local.setUint16(8, 0, true); // method: store
        local.setUint16(10, dosTime, true);
        local.setUint16(12, dosDate, true);
        local.setUint32(14, sum, true);
        local.setUint32(18, data.length, true); // compressed size
        local.setUint32(22, data.length, true); // uncompressed size
        local.setUint16(26, nameBytes.length, true);
        local.setUint16(28, 0, true); // extra length
        chunks.push(new Uint8Array(local.buffer), nameBytes, data);

        const dir = new DataView(new ArrayBuffer(46));
        dir.setUint32(0, 0x02014b50, true); // central directory signature
        dir.setUint16(4, 20, true); // version made by
        dir.setUint16(6, 20, true); // version needed
        dir.setUint16(8, 0x0800, true); // flag: UTF-8 filenames
        dir.setUint16(10, 0, true); // method: store
        dir.setUint16(12, dosTime, true);
        dir.setUint16(14, dosDate, true);
        dir.setUint32(16, sum, true);
        dir.setUint32(20, data.length, true);
        dir.setUint32(24, data.length, true);
        dir.setUint16(28, nameBytes.length, true);
        // extra/comment lengths, disk number, internal/external attrs stay 0
        dir.setUint32(42, offset, true); // relative offset of local header
        centralParts.push(new Uint8Array(dir.buffer), nameBytes);

        offset += 30 + nameBytes.length + data.length;
    }

    const centralSize = centralParts.reduce((n, part) => n + part.length, 0);
    const eocd = new DataView(new ArrayBuffer(22));
    eocd.setUint32(0, 0x06054b50, true); // end of central directory signature
    eocd.setUint16(8, entries.length, true); // entries on this disk
    eocd.setUint16(10, entries.length, true); // total entries
    eocd.setUint32(12, centralSize, true);
    eocd.setUint32(16, offset, true);
    chunks.push(...centralParts, new Uint8Array(eocd.buffer));

    return new Blob(chunks, { type: "application/zip" });
}

async function downloadAllShotsAsZip() {
    if (!state.transport || state.shots.length === 0 || state.downloadingAll) return;
    state.downloadingAll = true;
    els.downloadAllBtn.disabled = true;
    els.transferBar.classList.remove("hidden");
    els.transferFill.style.width = "0%";
    const entries = [];
    let failed = 0;
    try {
        for (let i = 0; i < state.shots.length; i++) {
            if (!state.transport) break; // disconnected mid-download
            const shot = state.shots[i];
            els.transferLabel.textContent = `Saving ${shot.name} (${i + 1}/${state.shots.length})…`;
            try {
                // Reuse already-loaded blobs when available so Download All
                // doesn't re-fetch everything over a slow BLE link.
                const blob = shot.blob || (await state.transport.getScreenshot(shot.name));
                entries.push({ name: shot.name, data: new Uint8Array(await blob.arrayBuffer()) });
            } catch (err) {
                failed++;
                showToast(`Failed to fetch ${shot.name}: ${err.message}`, true);
            }
            els.transferFill.style.width = `${Math.round(((i + 1) / state.shots.length) * 100)}%`;
        }
        if (entries.length > 0) {
            const now = new Date();
            const stamp = `${now.getFullYear()}${String(now.getMonth() + 1).padStart(2, "0")}${String(now.getDate()).padStart(2, "0")}-${String(now.getHours()).padStart(2, "0")}${String(now.getMinutes()).padStart(2, "0")}${String(now.getSeconds()).padStart(2, "0")}`;
            downloadBlob(buildStoreZip(entries), `sol-reader-screenshots-${stamp}.zip`);
            showToast(
                `Saved ${entries.length} screenshot${entries.length === 1 ? "" : "s"} to ZIP${failed ? ` (${failed} failed)` : ""}`,
                failed > 0
            );
        } else if (failed > 0) {
            showToast(`Download failed for all ${failed} screenshots`, true);
        }
    } finally {
        state.downloadingAll = false;
        els.downloadAllBtn.disabled = !state.transport;
        els.transferBar.classList.add("hidden");
    }
}

async function refreshScreenshots({ autoLoad = true } = {}) {
    if (!state.transport) return;
    const prevByName = new Map(state.shots.map((s) => [s.name, s]));
    const items = await state.transport.listScreenshots();
    const nextShots = [];
    for (const item of items) {
        const prev = prevByName.get(item.name);
        if (prev && prev.blob) {
            prev.size = item.size;
            nextShots.push(prev);
            prevByName.delete(item.name);
        } else {
            nextShots.push({ name: item.name, size: item.size, url: null, blob: null, loading: false, error: null });
        }
    }
    for (const old of prevByName.values()) {
        if (old.url) URL.revokeObjectURL(old.url);
    }
    state.shots = nextShots;
    renderGallery();
    if (autoLoad) {
        await loadAllShotsSequentially();
    }
}

async function deleteSingleShot(shot) {
    if (!state.transport) return;
    try {
        await state.transport.deleteScreenshot(shot.name);
        if (shot.url) URL.revokeObjectURL(shot.url);
        state.shots = state.shots.filter((s) => s.name !== shot.name);
        if (state.lightboxShot && state.lightboxShot.name === shot.name) {
            closeLightbox();
        }
        renderGallery();
        showToast(`Deleted ${shot.name}`);
    } catch (err) {
        showToast(err.message, true);
    }
}

function downloadBlob(blob, filename) {
    const url = URL.createObjectURL(blob);
    const a = document.createElement("a");
    a.href = url;
    a.download = filename;
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
}

async function copyShotImage(shot) {
    if (!shot || !shot.blob) return;
    if (!navigator.clipboard || typeof ClipboardItem === "undefined") {
        showToast("Clipboard image copy is not supported in this browser", true);
        return;
    }
    try {
        await navigator.clipboard.write([new ClipboardItem({ "image/png": shot.blob })]);
        showToast("Screenshot copied to clipboard");
    } catch (err) {
        showToast(`Copy failed: ${err.message}`, true);
    }
}

function applyLightboxZoom() {
    if (!els.lightboxImg.naturalWidth) return;
    els.lightboxImg.style.width = `${els.lightboxImg.naturalWidth * state.zoom}px`;
    els.lightboxImg.style.height = `${els.lightboxImg.naturalHeight * state.zoom}px`;
    document.querySelectorAll(".zoom-btn").forEach((btn) => {
        btn.classList.toggle("active", Number(btn.dataset.zoom) === state.zoom);
    });
}

function openLightbox(shot) {
    state.lightboxShot = shot;
    els.lightboxTitle.textContent = shot.name;
    els.lightboxMeta.textContent = formatShotSubtitle(shot);
    els.lightboxImg.onload = () => applyLightboxZoom();
    els.lightboxImg.src = shot.url;
    els.lightbox.classList.remove("hidden");
}

function closeLightbox() {
    state.lightboxShot = null;
    els.lightbox.classList.add("hidden");
    els.lightboxImg.removeAttribute("src");
}

async function disconnect() {
    state.autoLoadToken++;
    closeLightbox();
    if (state.transport) {
        const t = state.transport;
        state.transport = null;
        await t.close();
    }
    revokeShotUrls();
    state.shots = [];
    setConnectionUI(null);
    renderGallery();
}

function handleTransportLost(transport) {
    if (!state.mode || (transport && state.transport !== transport)) return;
    state.autoLoadToken++;
    closeLightbox();
    state.transport = null;
    revokeShotUrls();
    state.shots = [];
    setConnectionUI(null);
    renderGallery();
    showToast("Device disconnected", true);
}

async function connectUsb() {
    if (!("serial" in navigator)) {
        showToast("Web Serial is not supported in this browser", true);
        return;
    }
    if (state.connecting) return;
    state.connecting = true;
    try {
        await disconnect();
        let port;
        try {
            const options = els.usbFilterToggle.checked ? { filters: [{ usbVendorId: 0x303a }] } : {};
            port = await navigator.serial.requestPort(options);
        } catch (err) {
            if (err.name !== "NotFoundError") showToast(err.message, true);
            return;
        }

        const transport = new UsbTransport(port);
        try {
            await transport.open();
            state.transport = transport;
            setConnectionUI("usb");
            const info = await transport.getDeviceInfo();
            renderDeviceInfo(info);
            renderPairedList(await transport.listPaired());
            await refreshScreenshots();
            showToast("Connected via USB");
        } catch (err) {
            if (state.transport === transport) {
                state.transport = null;
                revokeShotUrls();
                state.shots = [];
                setConnectionUI(null);
                renderGallery();
            }
            await transport.close();
            const hint = err.message.includes("CONNECT")
                ? "No response on that port — Sol Reader exposes two USB serial ports; try picking the first CDC port."
                : err.message;
            showToast(hint, true);
        }
    } finally {
        state.connecting = false;
    }
}

async function connectBle() {
    if (!("bluetooth" in navigator)) {
        showToast("Web Bluetooth is not supported in this browser", true);
        return;
    }
    if (state.connecting) return;
    const keys = loadKeys();
    if (keys.length === 0) {
        showToast("No pairing key found. Connect over USB to pair this browser, or import a key.", true);
        return;
    }
    state.connecting = true;
    try {
        await disconnect();
        let device;
        try {
            device = await navigator.bluetooth.requestDevice({
                filters: [{ services: [SOL_SERVICE_UUID] }],
            });
        } catch (err) {
            if (err.name !== "NotFoundError") showToast(err.message, true);
            return;
        }

        const transport = new BleTransport(device);
        try {
            await transport.open(keys);
            state.transport = transport;
            setConnectionUI("ble");
            const info = await transport.getDeviceInfo();
            renderDeviceInfo(info);
            await refreshScreenshots();
            showToast("Connected wirelessly via Bluetooth");
        } catch (err) {
            if (state.transport === transport) {
                state.transport = null;
                revokeShotUrls();
                state.shots = [];
                setConnectionUI(null);
                renderGallery();
            }
            await transport.close();
            showToast(err.message, true);
        }
    } finally {
        state.connecting = false;
    }
}

async function loadLatestFirmwareBanner() {
    if (location.protocol === "file:") return;
    try {
        const resp = await fetch("./firmware/latest.json", { cache: "no-store" });
        if (!resp.ok) return;
        const data = await resp.json();
        const fw = data && data.latest_glasses_firmware;
        if (fw && fw.version) {
            els.firmwarePill.textContent = `Latest FW: ${fw.version}`;
            els.firmwarePill.classList.remove("hidden");
        }
    } catch {}
}

function checkBrowserCompatibility() {
    const hasSerial = "serial" in navigator;
    const hasBle = "bluetooth" in navigator;
    if (!hasSerial) els.connectUsbBtn.disabled = true;
    if (!hasBle) els.connectBleBtn.disabled = true;
    if (!hasSerial || !hasBle) {
        const missing = [];
        if (!hasSerial) missing.push("Web Serial (USB)");
        if (!hasBle) missing.push("Web Bluetooth (BLE)");
        els.compatBanner.textContent = `${missing.join(" and ")} unavailable in this browser. Use desktop Chrome, Edge, or Arc (or Bluefy on iOS for BLE).`;
        els.compatBanner.classList.remove("hidden");
    }
}

els.connectUsbBtn.addEventListener("click", connectUsb);
els.connectBleBtn.addEventListener("click", connectBle);
els.disconnectBtn.addEventListener("click", disconnect);

els.pairBrowserBtn.addEventListener("click", async () => {
    if (state.mode !== "usb" || !state.transport) return;
    const label = (els.pairLabelInput.value || "web-browser").trim();
    if (!/^[A-Za-z0-9._@-]{1,32}$/.test(label)) {
        showToast("Label must be 1–32 chars (letters, digits, . _ - @)", true);
        return;
    }
    try {
        const entry = getOrCreatePrimaryKey(label);
        await state.transport.pair(label, entry.key);
        addOrUpdateLocalKey(label, entry.key);
        renderPairedList(await state.transport.listPaired());
        showToast(`Paired browser as '${label}'`);
    } catch (err) {
        showToast(err.message, true);
    }
});

els.refreshPairedBtn.addEventListener("click", async () => {
    if (state.mode !== "usb" || !state.transport) return;
    try {
        renderPairedList(await state.transport.listPaired());
    } catch (err) {
        showToast(err.message, true);
    }
});

els.copyKeyBtn.addEventListener("click", async () => {
    const keys = loadKeys();
    if (keys.length === 0) return;
    try {
        await navigator.clipboard.writeText(keys[0].key);
        showToast("Copied hex key to clipboard");
    } catch (err) {
        showToast(`Clipboard copy failed: ${err.message}`, true);
    }
});

els.clearKeysBtn.addEventListener("click", () => {
    saveKeys([]);
    showToast("Cleared saved browser keys");
});

els.importKeyBtn.addEventListener("click", () => {
    const raw = els.importKeyInput.value.trim();
    if (!isValidHexKey(raw)) {
        showToast("Key must be 32–128 hex characters (even length)", true);
        return;
    }
    const label = (els.pairLabelInput.value || "imported").trim() || "imported";
    addOrUpdateLocalKey(label, raw);
    els.importKeyInput.value = "";
    showToast("Saved imported key");
});

els.captureBtn.addEventListener("click", async () => {
    if (!state.transport) return;
    els.captureBtn.disabled = true;
    try {
        const captured = await state.transport.captureScreenshot();
        showToast(`Captured ${captured.name}`);
        await refreshScreenshots();
    } catch (err) {
        showToast(err.message, true);
    } finally {
        els.captureBtn.disabled = !state.transport;
    }
});

els.refreshShotsBtn.addEventListener("click", async () => {
    try {
        await refreshScreenshots();
    } catch (err) {
        showToast(err.message, true);
    }
});

els.loadAllBtn.addEventListener("click", loadAllShotsSequentially);
els.downloadAllBtn.addEventListener("click", downloadAllShotsAsZip);

els.deleteAllBtn.addEventListener("click", async () => {
    if (!state.transport || state.shots.length === 0) return;
    if (!confirm(`Delete all ${state.shots.length} screenshots from the glasses?`)) return;
    try {
        state.autoLoadToken++;
        await state.transport.deleteAllScreenshots();
        revokeShotUrls();
        state.shots = [];
        closeLightbox();
        renderGallery();
        showToast("All screenshots deleted");
    } catch (err) {
        showToast(err.message, true);
    }
});

els.lightboxClose.addEventListener("click", closeLightbox);
els.lightboxBackdrop.addEventListener("click", closeLightbox);
els.lightboxDownload.addEventListener("click", () => {
    if (state.lightboxShot && state.lightboxShot.blob) {
        downloadBlob(state.lightboxShot.blob, state.lightboxShot.name);
    }
});
els.lightboxCopy.addEventListener("click", () => copyShotImage(state.lightboxShot));
els.lightboxDelete.addEventListener("click", () => {
    if (state.lightboxShot) deleteSingleShot(state.lightboxShot);
});

document.querySelectorAll(".zoom-btn").forEach((btn) => {
    btn.addEventListener("click", () => {
        state.zoom = Number(btn.dataset.zoom) || 2;
        applyLightboxZoom();
    });
});

document.addEventListener("keydown", (e) => {
    if (e.key === "Escape" && !els.lightbox.classList.contains("hidden")) {
        closeLightbox();
    }
});

checkBrowserCompatibility();
renderKeyStatus();
renderGallery();
loadLatestFirmwareBanner();
