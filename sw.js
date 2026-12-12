// =====================================================================
//  Service worker - uloží aplikáciu do telefónu, aby fungovala aj bez internetu
//
//  Stránka (index.html): najprv sa skúsi stiahnuť nová verzia z GitHubu.
//    Keď do 3 s nepríde (strelnica bez signálu), použije sa uložená kópia.
//  Ikony a manifest: berú sa rovno z uloženej kópie.
//
//  Keď zmeníš ikony alebo manifest, zvýš číslo v CACHE (v2, v3...),
//  aby si telefón stiahol nové. Zmeny v index.html prídu aj bez toho.
// =====================================================================
const CACHE = 'shot-timer-v1';
const FILES = [
  './',
  './index.html',
  './manifest.webmanifest',
  './icon-192.png',
  './icon-512.png',
  './icon-maskable-512.png',
];

// Inštalácia: stiahni všetky súbory do cache
self.addEventListener('install', e => {
  e.waitUntil(caches.open(CACHE).then(c => c.addAll(FILES)));
  self.skipWaiting();                 // nová verzia sa aktivuje hneď
});

// Aktivácia: zmaž staré verzie cache
self.addEventListener('activate', e => {
  e.waitUntil(
    caches.keys().then(keys =>
      Promise.all(keys.filter(k => k !== CACHE).map(k => caches.delete(k))))
  );
  self.clients.claim();
});

const timeout = ms => new Promise((_, reject) => setTimeout(() => reject(new Error('timeout')), ms));

self.addEventListener('fetch', e => {
  const req = e.request;
  if (req.method !== 'GET') return;

  // Otvorenie stránky: najprv internet, potom uložená kópia
  if (req.mode === 'navigate') {
    e.respondWith(
      Promise.race([fetch(req), timeout(3000)])
        .then(res => {
          if (res.ok) {                 // ulož len platnú stránku, nie chybu 404
            const copy = res.clone();
            caches.open(CACHE).then(c => c.put('./index.html', copy));
          }
          return res;
        })
        .catch(() => caches.match('./index.html'))
    );
    return;
  }

  // Ostatné súbory: najprv cache, potom internet
  e.respondWith(caches.match(req).then(hit => hit || fetch(req)));
});
