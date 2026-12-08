// Service worker: щоб застосунок відкривався й без мережі (картинки й сторінка беруться з кешу).
// MQTT працює через WebSocket і кешуванню не підлягає: без інтернету керування й статус недоступні.
var CACHE = "tama-v2";
var MQTT_LIB = "https://cdn.jsdelivr.net/npm/mqtt@5.10.1/dist/mqtt.min.js";
var FILES = [
  "./", "./index.html", "./manifest.webmanifest",
  "./icons/icon-192.png", "./icons/icon-512.png",
  "../assets/sprites/happy_open.png", "../assets/sprites/happy_blink.png", "../assets/sprites/sad.png",
  "../assets/sprites/hungry.png", "../assets/sprites/sleep.png", "../assets/sprites/rain.png",
  "../assets/sprites/snow.png", "../assets/sprites/eat.png", "../assets/sprites/play.png"
];

self.addEventListener("install", function (e) {
  e.waitUntil(caches.open(CACHE).then(function (c) {
    // бібліотека MQTT.js з CDN: зберігаємо як "непрозору" відповідь, щоб сторінка працювала й без мережі
    var lib = fetch(new Request(MQTT_LIB, { mode: "no-cors" })).then(function (r) { return c.put(MQTT_LIB, r); }).catch(function () {});
    return Promise.all([c.addAll(FILES), lib]);
  }));
  self.skipWaiting();
});

self.addEventListener("activate", function (e) {
  e.waitUntil(caches.keys().then(function (keys) {
    return Promise.all(keys.filter(function (k) { return k !== CACHE; }).map(function (k) { return caches.delete(k); }));
  }));
  self.clients.claim();
});

// Спершу мережа (щоб оновлення приходили), якщо її немає - кеш
self.addEventListener("fetch", function (e) {
  if (e.request.method !== "GET") return;
  e.respondWith(
    fetch(e.request).then(function (resp) {
      var copy = resp.clone();
      if (resp.ok || resp.type === "opaque") caches.open(CACHE).then(function (c) { c.put(e.request, copy); });
      return resp;
    }).catch(function () { return caches.match(e.request); })
  );
});
