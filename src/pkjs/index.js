// Phone side: talks to the TickTick Open API and streams rows to the watch.
var Clay = require('@rebble/clay');
var clay = new Clay(require('./config'), null, { autoHandleEvents: false });

var API = 'https://api.ticktick.com/open/v1';
var MAX_ROWS = 60;

// Keep in step with the enums in src/c/main.c
var BEGIN_TASKS = 1, BEGIN_LISTS = 2, ITEM = 3, END = 4, STATUS = 5, DONE_OK = 6, DONE_FAIL = 7, ADDED = 8, ADD_FAIL = 9, DEFAULT_SET = 10;
var SHOW_LIST = 10, GET_LISTS = 11, COMPLETE = 12, REFRESH = 13, ADD = 14, SET_DEFAULT = 15;

var gen = 0;
var lists = { gen: 0, rows: [] };
var tasks = { gen: 0, rows: [] };
var current = null;                 // the list on screen; null means "the default"
var request = { tasks: 0, lists: 0 };  // lets a newer request cancel an older one

// ---- outgoing queue: one AppMessage in flight at a time ----
var queue = [];
var sending = false;

function send(msg, stream) {
  queue.push({ msg: msg, stream: stream, tries: 0 });
  pump();
}

function drop(stream) {
  queue = queue.filter(function (q, i) { return (sending && i === 0) || q.stream !== stream; });
}

function pump() {
  if (sending || !queue.length) return;
  sending = true;
  var head = queue[0];
  Pebble.sendAppMessage(head.msg, function () {
    queue.shift();
    sending = false;
    pump();
  }, function () {
    sending = false;
    if (++head.tries >= 3) queue.shift();
    setTimeout(pump, 200);
  });
}

// ---- text helpers ----
function cut(text, maxBytes) {
  var out = '', used = 0;
  for (var i = 0; i < text.length; i++) {
    var ch = text.charAt(i);
    var code = text.charCodeAt(i);
    if (code >= 0xD800 && code <= 0xDBFF) ch += text.charAt(++i);
    var size = ch.length === 2 ? 4 : code < 0x80 ? 1 : code < 0x800 ? 2 : 3;
    if (used + size > maxBytes) break;
    out += ch;
    used += size;
  }
  return out;
}

// Most emoji show as blank boxes on the watch, so remove them
function clean(text) {
  var stripped = String(text || '')
    .replace(/[\uD800-\uDBFF][\uDC00-\uDFFF]|[\u2600-\u27BF\uFE0F\u200D]/g, '')
    .replace(/\s+/g, ' ').trim();
  return stripped || String(text || '(untitled)');
}

function norm(name) { return clean(name).toLowerCase().replace(/[^a-z0-9\u00C0-\uD7FF]/g, ''); }

// ---- settings ----
function setting(key, fallback) {
  return (localStorage.getItem(key) || '').trim() || fallback;
}

function status(text) {
  send({ Type: STATUS, Text: cut(text, 90) }, 'tasks');
}

// ---- TickTick ----
function api(method, path, ok, fail, payload) {
  var token = setting('token', '').replace(/^Bearer\s+/i, '');
  if (!token) return fail('Add your TickTick token in the app settings');
  var xhr = new XMLHttpRequest();
  xhr.open(method, API + path);
  xhr.setRequestHeader('Authorization', 'Bearer ' + token);
  xhr.timeout = 15000;
  xhr.onload = function () {
    if (xhr.status === 401) return fail('TickTick rejected the token. Check settings');
    if (xhr.status < 200 || xhr.status >= 300) return fail('TickTick error ' + xhr.status);
    var body = null;
    if (xhr.responseText) {
      try { body = JSON.parse(xhr.responseText); } catch (e) { return fail('Bad reply from TickTick'); }
    }
    ok(body);
  };
  xhr.onerror = function () { fail('Cannot reach TickTick'); };
  xhr.ontimeout = function () { fail('TickTick timed out'); };
  if (payload) xhr.setRequestHeader('Content-Type', 'application/json');
  xhr.send(payload ? JSON.stringify(payload) : null);
}

function byOrder(a, b) { return (a.sortOrder || 0) - (b.sortOrder || 0); }

function fetchLists(ok, fail) {
  api('GET', '/project', function (projects) {
    var found = (projects || []).filter(function (p) { return !p.closed && p.kind !== 'NOTE'; })
      .sort(byOrder)
      .map(function (p) { return { id: p.id, name: p.name }; });
    // The API leaves the Inbox out of /project, so add it by hand
    found.unshift({ id: 'inbox', name: 'Inbox' });
    ok(found);
  }, fail);
}

function stream(kind, type, title, rows, total) {
  var store = kind === 'tasks' ? tasks : lists;
  store.gen = ++gen;
  store.rows = rows;
  store.list = current;   // the list these rows belong to
  drop(kind);
  send({ Type: type, Gen: store.gen, Count: total, Text: cut(title, 30) }, kind);
  rows.forEach(function (row, i) {
    send({ Type: ITEM, Gen: store.gen, Index: i, Text: cut(row.name, 63) }, kind);
  });
  send({ Type: END, Gen: store.gen }, kind);
}

function showList(list) {
  var mine = ++request.tasks;
  current = list;
  api('GET', '/project/' + encodeURIComponent(list.id) + '/data', function (data) {
    if (mine !== request.tasks) return;
    var rows = ((data && data.tasks) || []).filter(function (t) { return !t.status; })
      .sort(byOrder)
      .map(function (t) { return { id: t.id, projectId: t.projectId || list.id, name: clean(t.title) }; });
    stream('tasks', BEGIN_TASKS, clean(list.name), rows.slice(0, MAX_ROWS), rows.length);
  }, function (message) {
    if (mine === request.tasks) status(message);
  });
}

function showDefault() {
  var mine = ++request.tasks;
  var wanted = setting('defaultList', 'Shopping');
  fetchLists(function (found) {
    if (mine !== request.tasks) return;
    var savedId = setting('defaultId', '');   // set from the watch
    var match = found.filter(function (l) { return l.id === savedId; })[0] ||
                found.filter(function (l) { return norm(l.name) === norm(wanted); })[0] ||
                found.filter(function (l) { return norm(l.name).indexOf(norm(wanted)) >= 0; })[0];
    if (match) showList(match);
    else status('No list named ' + wanted + '. Hold Select to pick one');
  }, function (message) {
    if (mine === request.tasks) status(message);
  });
}

function reload() {
  if (current) showList(current);
  else showDefault();
}

function showLists() {
  var mine = ++request.lists;
  fetchLists(function (found) {
    if (mine !== request.lists) return;
    var rows = found.slice(0, MAX_ROWS);
    stream('lists', BEGIN_LISTS, 'Lists', rows.map(function (l) {
      return { id: l.id, name: clean(l.name) };
    }), rows.length);
  }, function (message) {
    if (mine === request.lists) send({ Type: STATUS, Text: cut(message, 90), Index: 1 }, 'lists');
  });
}

function complete(taskGen, index) {
  var result = function (type) { send({ Type: type, Gen: taskGen, Index: index }, 'done'); };
  var task = taskGen === tasks.gen && tasks.rows[index];
  if (!task) return result(DONE_FAIL);
  api('POST', '/project/' + encodeURIComponent(task.projectId) + '/task/' +
      encodeURIComponent(task.id) + '/complete',
    function () { result(DONE_OK); },
    function () { result(DONE_FAIL); });
}

function add(taskGen, text) {
  var fail = function () { send({ Type: ADD_FAIL, Gen: taskGen }, 'done'); };
  var title = String(text || '').trim();
  var list = tasks.list, rows = tasks.rows;
  if (taskGen !== tasks.gen || !list || !title) return fail();
  var payload = { title: title };
  // Without a projectId, TickTick files the task in the Inbox
  if (list.id !== 'inbox') payload.projectId = list.id;
  api('POST', '/task', function (task) {
    if (!task || !task.id) return fail();
    var index = rows.push({ id: task.id, projectId: task.projectId || list.id, name: clean(title) }) - 1;
    send({ Type: ADDED, Gen: taskGen, Index: index, Text: cut(clean(title), 63) }, 'done');
  }, fail, payload);
}

function setDefault(listGen, index) {
  var list = listGen === lists.gen && lists.rows[index];
  if (!list) return;
  localStorage.setItem('defaultList', list.name);
  localStorage.setItem('defaultId', list.id);
  clay.setSettings('DefaultList', list.name);   // so the settings page shows it too
  send({ Type: DEFAULT_SET, Text: cut(list.name, 30) }, 'done');
}

// ---- events ----
Pebble.addEventListener('ready', showDefault);

Pebble.addEventListener('appmessage', function (e) {
  var m = e.payload;
  if (m.Type === GET_LISTS) showLists();
  else if (m.Type === SHOW_LIST && m.Gen === lists.gen && lists.rows[m.Index]) showList(lists.rows[m.Index]);
  else if (m.Type === COMPLETE) complete(m.Gen, m.Index);
  else if (m.Type === ADD) add(m.Gen, m.Text);
  else if (m.Type === SET_DEFAULT) setDefault(m.Gen, m.Index);
  else reload();
});

Pebble.addEventListener('showConfiguration', function () {
  Pebble.openURL(clay.generateUrl());
});

Pebble.addEventListener('webviewclosed', function (e) {
  if (!e || !e.response) return;
  // Stored on the phone only; the token is never sent to the watch
  var values = clay.getSettings(e.response, false);
  var read = function (key) {
    var v = values[key];
    return String((v && v.value !== undefined ? v.value : v) || '').trim();
  };
  localStorage.setItem('token', read('Token'));
  // A different name typed in settings replaces the choice made on the watch
  if (read('DefaultList') !== setting('defaultList', 'Shopping')) localStorage.setItem('defaultId', '');
  localStorage.setItem('defaultList', read('DefaultList'));
  current = null;
  showDefault();
});
