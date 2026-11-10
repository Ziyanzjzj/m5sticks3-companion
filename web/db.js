// db.js — minimal promise wrapper over IndexedDB. One database per PET_ID.
//   msgs   (keyPath id)   chat history, voice PCM stored inline as ArrayBuffer
//   events (keyPath seq)  interaction log (§6)
//   outbox (autoIncrement) pending publishes {suffix, payload, retain, msgId}
//   kv                    small values (lastSeq, …)

let dbp = null;

export function openDb(petId) {
  dbp = new Promise((resolve, reject) => {
    const req = indexedDB.open(`companion-${petId}`, 1);
    req.onupgradeneeded = () => {
      const db = req.result;
      db.createObjectStore('msgs', { keyPath: 'id' });
      db.createObjectStore('events', { keyPath: 'seq' });
      db.createObjectStore('outbox', { autoIncrement: true });
      db.createObjectStore('kv');
    };
    req.onsuccess = () => resolve(req.result);
    req.onerror = () => reject(req.error);
  });
  return dbp;
}

async function run(store, mode, fn) {
  const db = await dbp;
  return new Promise((resolve, reject) => {
    const tx = db.transaction(store, mode);
    const r = fn(tx.objectStore(store));
    tx.oncomplete = () => resolve(r && 'result' in r ? r.result : undefined);
    tx.onerror = () => reject(tx.error);
    tx.onabort = () => reject(tx.error); // e.g. QuotaExceededError
  });
}

export const get = (s, k) => run(s, 'readonly', (os) => os.get(k));
export const put = (s, v, k) => run(s, 'readwrite', (os) => os.put(v, k));
export const del = (s, k) => run(s, 'readwrite', (os) => os.delete(k));
export const all = (s) => run(s, 'readonly', (os) => os.getAll());
export const count = (s) => run(s, 'readonly', (os) => os.count());
export const clear = (s) => run(s, 'readwrite', (os) => os.clear());

// [[key, value], …] in key order
export async function entries(s) {
  const db = await dbp;
  return new Promise((resolve, reject) => {
    const out = [];
    const req = db.transaction(s).objectStore(s).openCursor();
    req.onsuccess = () => {
      const c = req.result;
      if (!c) return resolve(out);
      out.push([c.key, c.value]);
      c.continue();
    };
    req.onerror = () => reject(req.error);
  });
}

export function putMany(s, values) {
  return run(s, 'readwrite', (os) => { values.forEach((v) => os.put(v)); });
}

// Delete the oldest keys so at most `max` remain.
export async function trim(s, max) {
  const n = await count(s);
  if (n <= max) return;
  const db = await dbp;
  await new Promise((resolve) => {
    let left = n - max;
    const tx = db.transaction(s, 'readwrite');
    tx.objectStore(s).openCursor().onsuccess = (e) => {
      const c = e.target.result;
      if (!c || left-- <= 0) return;
      c.delete();
      c.continue();
    };
    tx.oncomplete = resolve;
    tx.onabort = tx.onerror = resolve; // best effort
  });
}
