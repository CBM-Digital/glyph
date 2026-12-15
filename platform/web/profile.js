// Pass the exact bytes on the heap. A profile can exceed the Wasm stack size.
Module['inspectProfile'] = function (bytes, key, schema) {
  if (!(bytes instanceof Uint8Array) || !bytes.length || bytes.length > 4194304) return "damaged";
  try {
    new TextDecoder("utf-8", {fatal: true}).decode(bytes);
  } catch {
    return "damaged";
  }
  const ptr = _malloc(bytes.length);
  if (!ptr) throw Error("Cannot allocate profile buffer");
  try {
    HEAPU8.set(bytes, ptr);
    return Module['ccall']("glyph_inspect_profile", "string",
      ["number", "number", "string", "number"], [ptr, bytes.length, key, schema]);
  } finally {
    _free(ptr);
  }
};


// One profile per document. The optional writer lock is held until navigation.
// The revision check inside IndexedDB is authoritative even without Web Locks.
Module['createProfile'] = function (id, {
  database = "glyph-saves", lockPrefix = "glyph-save:", key = "", schema = 0,
  onConflict = () => {}
} = {}) {
  if (!/^[A-Za-z0-9_-]+$/.test(id)) throw Error("Invalid profile ID");
  const player = Module;
  const directory = "/saves/" + id;
  const profilePath = directory + "/profile.glyphdata";
  let saves, saveRevision, pendingSave;
  let dirty = false;
  let status = "new";
  const inspectEnvelope = bytes => player['inspectProfile'](bytes, key, schema);

  function openSaves() {
    return new Promise((resolve, reject) => {
      const request = indexedDB.open(database, 1);
      request.onupgradeneeded = () => request.result.createObjectStore("profiles");
      request.onsuccess = () => resolve(request.result);
      request.onerror = () => reject(request.error);
    });
  }

  // Read and conditionally replace in the same IndexedDB transaction. This
  // is the write fence even where Web Locks are unavailable (e.g. LAN HTTP).
  function profileTransaction(update) {
    return new Promise((resolve, reject) => {
      const tx = saves.transaction("profiles", update ? "readwrite" : "readonly");
      const store = tx.objectStore("profiles");
      const read = store.get(id);
      let result;
      read.onsuccess = () => {
        const current = read.result;
        result = update ? update(current) : current;
        if (update && result !== current && result !== undefined) store.put(result, id);
      };
      tx.oncomplete = () => resolve(result);
      tx.onabort = () => reject(tx.error ?? Error("Save transaction aborted"));
    });
  }

  function requestWriter(id) {
    if (!navigator.locks) return Promise.resolve(true);
    return new Promise((resolve, reject) => {
      navigator.locks.request(lockPrefix + id, {ifAvailable: true}, lock => {
        resolve(!!lock);
        // The document owns the lock until it closes or reloads. Backgrounding
        // does not hand its in-memory state to another tab.
        if (lock) return new Promise(() => {});
      }).catch(reject);
    });
  }

  function keepOriginals(record) {
    return new Promise((resolve, reject) => {
      const tx = saves.transaction("profiles", "readwrite");
      const store = tx.objectStore("profiles");
      const key = id + ":originals";
      const read = store.get(key);
      read.onsuccess = () => {
        // Never overwrite the first exported pair on later recovery attempts.
        if (!read.result) store.add(record, key);
        else if (read.result.revision !== record.revision) store.put(record, key + ":" + record.revision);
      };
      tx.oncomplete = resolve;
      tx.onabort = () => reject(tx.error);
    });
  }

  async function restore() {
    if (status !== "new") throw Error("Profile already opened");
    status = "loading";
    player.FS.mkdirTree(directory);
    try {
      if (!await requestWriter(id)) {
        status = "locked";
        return "";
      }
      saves = await openSaves();
      let record = await profileTransaction();
      // Import IDBFS once. Older tabs can continue writing there without
      // overwriting the migrated record.
      if (!record) {
        const legacy = {revision: 0, bytes: null, backup: null};
        player.FS.mount(player.IDBFS, {}, directory);
        try {
          await new Promise((resolve, reject) =>
            player.FS.syncfs(true, error => error ? reject(error) : resolve()));
          if (player.FS.analyzePath(profilePath).exists) legacy.bytes = player.FS.readFile(profilePath);
          const backupPath = profilePath + ".bak";
          if (player.FS.analyzePath(backupPath).exists) legacy.backup = player.FS.readFile(backupPath);
        } finally {
          player.FS.unmount(directory);
        }
        record = await profileTransaction(current => current ?? legacy);
      }
      if (!Number.isSafeInteger(record.revision) || record.revision < 0)
        throw Error("Invalid profile revision");
      if (record.bytes != null || record.backup != null) {
        const primary = inspectEnvelope(record.bytes);
        const backup = inspectEnvelope(record.backup);
        if (primary !== "valid" || (record.backup != null && backup !== "valid")) {
          await keepOriginals(record);
          if (primary === "future" || backup === "future" ||
              (primary !== "valid" && backup !== "valid")) {
            status = "recovery";
            return "";
          }
          // Use the known-good file in memory. The durable pair is unchanged
          // until the next successful, revision-checked transaction.
          if (primary !== "valid") record = {...record, bytes: record.backup};
          else record = {...record, backup: null};
        }
      }
      if (record.bytes) player.FS.writeFile(profilePath, record.bytes);
      if (record.backup) player.FS.writeFile(profilePath + ".bak", record.backup);
      saveRevision = record.revision;
      status = "ready";
      player.mediaScope = {database, id, ready: () => status === "ready"};
      return profilePath;
    } catch {
      status = "recovery";
      return "";
    }
  }

  function save() {
    if (status !== "ready") return;
    dirty = true;
    if (pendingSave) return pendingSave;
    pendingSave = Promise.resolve().then(async () => {
      try {
        do {
          dirty = false;
          const bytes = player.FS.readFile(profilePath);
          if (inspectEnvelope(bytes) !== "valid") throw Error("Invalid profile write");
          const saved = await profileTransaction(current => {
            if (current?.revision !== saveRevision || !Number.isSafeInteger(saveRevision + 1))
              return undefined;
            const backup = inspectEnvelope(current.bytes) === "valid" ? current.bytes : current.backup;
            return {revision: saveRevision + 1, bytes, backup};
          });
          if (!saved) throw Error("Stale profile revision");
          saveRevision = saved.revision;
        } while (dirty);
      } catch (error) {
        status = "locked";
        onConflict(error);
      } finally {
        pendingSave = undefined;
      }
    });
    return pendingSave;
  }

  return {
    restore, save, transaction: profileTransaction,
    get database() { return saves; },
    get revision() { return saveRevision; },
    get status() { return status; },
    get pending() { return pendingSave; }
  };
};
