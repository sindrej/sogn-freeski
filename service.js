// Keeps the game on the phone so that it starts without a network, or on a bad one, as fast as on a good one.
//
// tools/deploy_web.sh puts all that a page loads in a folder named after its content, game-HASH/, and lists it in version.json.
// So an address never means two versions. Each version has a store of its own, and is whole once the list lies there too.
"use strict";
const LIST = "version.json";
const STORE = "sogn-freeski-";
// The store of the first worker, which kept files without a folder, new ones over old.
const FIRST_STORE = "sogn-freeski";
// Milliseconds that a start waits for word of a new version, and then for the version itself.
const WORD = 1000;
const ARRIVAL = 3000;
// A download that is silent for longer is given up; the next start goes on with the files that are missing.
const SILENCE = 20000;

const scope = self.registration.scope;
const wait = (time) => new Promise((done) => setTimeout(done, time));
let renewing = null;

self.addEventListener("install", () => self.skipWaiting());
self.addEventListener("activate", (event) => event.waitUntil(self.clients.claim()));

self.addEventListener("fetch", (event) => {
	const { request } = event;
	const address = request.url.split(/[?#]/)[0];
	if (request.method !== "GET" || !address.startsWith(scope)) {
		return;
	}
	if (request.mode !== "navigate") {
		event.respondWith(file(event, address));
	} else if (address === scope || address === `${scope}index.html`) {
		event.respondWith(page(event));
	}
});

// The page says "started" when the game has loaded all it needs, so nothing here competes with that or takes it away.
self.addEventListener("message", (event) => {
	if (event.data === "started") {
		event.waitUntil(news().then(renew).then(tidy).catch(() => {}));
	}
});

async function page(event) {
	const kept = await newest();
	const old = kept ? null : await firstCopy();
	if (!kept && !old) {
		return fetch(scope, { cache: "no-cache" }).catch(async (error) => await anyPage() ?? Promise.reject(error));
	}
	const word = news();
	const renewal = word.then(renew);
	event.waitUntil(renewal.catch(() => {}));
	const list = await Promise.race([word.catch(() => {}), wait(WORD)]);
	if (list && list.version !== kept?.version) {
		await Promise.race([renewal.catch(() => {}), wait(ARRIVAL)]);
	}
	const chosen = await newest();
	return chosen ? pageOf(chosen.store, chosen.version) : old;
}

async function file(event, address) {
	const kept = await caches.match(address);
	if (kept) {
		return kept;
	}
	// Unless the page asks for the browser's own copy, past its cache: there a new try would wait for an earlier one that hangs.
	const { cache } = event.request;
	const fresh = await fetch(event.request, { cache: cache === "default" ? "no-store" : cache });
	const version = address.slice(scope.length).match(/^game-(\w+)\//)?.[1];
	if (version && fresh.ok) {
		const copy = fresh.clone();
		event.waitUntil(caches.open(STORE + version).then((store) => store.put(address, copy)).catch(() => {}));
	}
	return fresh;
}

// The whole version that was completed last.
async function newest() {
	let best = null;
	for (const name of await caches.keys()) {
		if (name.startsWith(STORE)) {
			const store = await caches.open(name);
			const list = await (await store.match(scope + LIST))?.json();
			if (list && !(best?.time > list.time)) {
				best = { ...list, store };
			}
		}
	}
	return best;
}

async function pageOf(store, version) {
	const kept = await store.match(`${scope}game-${version}/index.html`);
	// A new answer, since the kept one carries the address of the folder.
	return kept && new Response(kept.body, { headers: { "Content-Type": "text/html; charset=utf-8" } });
}

// A page without a whole version behind it, which can at least say that the game is not on the phone yet.
async function anyPage() {
	for (const name of await caches.keys()) {
		const kept = name.startsWith(STORE) && await pageOf(await caches.open(name), name.slice(STORE.length));
		if (kept) {
			return kept;
		}
	}
	return caches.match(scope);
}

// The page the first worker kept, if the whole game it belongs to is there. It may have put a newer page over it.
async function firstCopy() {
	if (!await caches.has(FIRST_STORE)) {
		return null;
	}
	const store = await caches.open(FIRST_STORE);
	const parts = await Promise.all(["index.js", "index.wasm", "index.pck"].map((name) => store.match(scope + name)));
	const kept = await store.match(scope) ?? await store.match(`${scope}index.html`);
	return parts.every(Boolean) && kept && !(await kept.clone().text()).includes("<base ") ? kept : null;
}

async function get(address) {
	const control = new AbortController();
	let timer;
	const listen = () => {
		clearTimeout(timer);
		timer = setTimeout(() => control.abort(), SILENCE);
	};
	listen();
	try {
		const fresh = await fetch(address, { cache: "no-store", signal: control.signal });
		if (!fresh.ok) {
			throw new Error(`${address}: ${fresh.status}`);
		}
		const parts = [];
		const reader = fresh.body.getReader();
		for (let part = await reader.read(); !part.done; part = await reader.read()) {
			parts.push(part.value);
			listen();
		}
		return new Response(new Blob(parts), { headers: { "Content-Type": fresh.headers.get("Content-Type") ?? "" } });
	} finally {
		clearTimeout(timer);
	}
}

async function news() {
	return (await get(scope + LIST)).json();
}

function renew(list) {
	renewing ??= complete(list).finally(() => { renewing = null; });
	return renewing;
}

// Makes the listed version whole, with as little as possible from the server.
async function complete(list) {
	const kept = await newest();
	if (kept?.version === list.version) {
		return;
	}
	const target = STORE + list.version;
	for (const name of await caches.keys()) {
		if (name.startsWith(STORE) && name !== target && name !== STORE + kept?.version) {
			await caches.delete(name);
		}
	}
	const store = await caches.open(target);
	for (const [name, hash] of Object.entries(list.files)) {
		const address = `${scope}game-${list.version}/${name}`;
		if (await store.match(address)) {
			continue;
		}
		const same = kept?.files[name] === hash && await kept.store.match(`${scope}game-${kept.version}/${name}`);
		await store.put(address, same || await caches.match(address) || await get(address));
	}
	await store.put(scope + LIST, Response.json({ ...list, time: Date.now() }));
}

// Leaves only the newest version, unless another page may still be loading an older one.
async function tidy() {
	const pages = await self.clients.matchAll({ type: "window", includeUncontrolled: true });
	const kept = await newest();
	if (!kept || pages.length > 1) {
		return;
	}
	for (const name of await caches.keys()) {
		if (name === FIRST_STORE || (name.startsWith(STORE) && name !== STORE + kept.version)) {
			await caches.delete(name);
		}
	}
}
