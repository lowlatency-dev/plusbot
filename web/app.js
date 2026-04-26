// ---------- utils ----------
const $ = (id) => document.getElementById(id);
const api = async (path, opts = {}) => {
  const r = await fetch(path, { credentials: 'include', ...opts });
  const ct = r.headers.get('content-type') || '';
  return ct.includes('json') ? r.json() : r.text();
};
const post = (path, body) => api(path, { method: 'POST', headers: {'Content-Type':'application/json'}, body: JSON.stringify(body) });

// ---------- вкладки ----------
document.querySelectorAll('.tab').forEach(t => t.onclick = () => {
  document.querySelectorAll('.tab').forEach(x => x.classList.remove('active'));
  document.querySelectorAll('.tab-body').forEach(x => x.classList.remove('active'));
  t.classList.add('active');
  $('tab-' + t.dataset.tab).classList.add('active');
});

// ---------- статус (poll) ----------
const AUTH_LABELS = ['Unknown','WaitTdlibParams','WaitPhoneNumber','WaitCode','WaitPassword','Ready','LoggingOut','Closed'];

async function pollStatus() {
  try {
    const s = await api('/api/status');
    $('toggleActive').checked = s.active;
    $('statusLabel').textContent = s.active ? 'ON' : 'OFF';
    $('authState').textContent = AUTH_LABELS[s.auth_state] || '?';
    $('updCount').textContent = s.updates_seen;
    $('reactCount').textContent = s.reactions_sent;
    $('lastLatency').textContent = s.last_latency_us;
    $('toggleDm').checked = s.test_dm_mode;
    $('dmLabel').textContent = 'DM режим: ' + (s.test_dm_mode ? 'ON' : 'OFF');
    if (document.activeElement.id !== 'dmMin') $('dmMin').value = s.test_dm_min;
    if (document.activeElement.id !== 'dmMax') $('dmMax').value = s.test_dm_max;
    $('responseText').value = s.response_text;
    renderAuthStep(s.auth_state);
  } catch(e) { /* ignore */ }
}
setInterval(pollStatus, 1000);
pollStatus();

// ---------- ON/OFF ----------
$('toggleActive').onchange = e => post('/api/toggle', {active: e.target.checked});

// ---------- DM режим ----------
$('toggleDm').onchange = e => post('/api/test_dm/mode', {enabled: e.target.checked});
$('btnDmRange').onclick = async () => {
  const mn = parseInt($('dmMin').value) || 0;
  const mx = parseInt($('dmMax').value) || 1000000000;
  const r = await post('/api/test_dm/range', {min_sum: mn, max_sum: mx});
  alert('диапазон сохранён: ' + r.min_sum + '...' + r.max_sum);
};

$('btnDmAdd').onclick = async () => {
  const uid = parseInt($('dmUserInput').value);
  if (!uid) return;
  await post('/api/test_dm/add_user', {user_id: uid});
  $('dmUserInput').value = '';
  loadDmUsers();
};

async function loadDmUsers() {
  const r = await api('/api/test_dm/users');
  $('dmUsers').innerHTML = '';
  for (const uid of r.users) {
    const el = document.createElement('div');
    el.className = 'item';
    el.innerHTML = `<span class="title">user <span class="id">${uid}</span></span>
      <button class="danger">×</button>`;
    el.querySelector('button').onclick = async () => {
      await post('/api/test_dm/remove_user', {user_id: uid});
      loadDmUsers();
    };
    $('dmUsers').appendChild(el);
  }
}
loadDmUsers();

// ---------- Поиск чатов ----------
$('btnSearch').onclick = async () => {
  const q = $('chatQuery').value.trim();
  if (!q) return;
  $('searchResults').innerHTML = '<div class="hint">ищем…</div>';
  const r = await api('/api/search_chats?q=' + encodeURIComponent(q));
  // r.chat_ids — массив id. По id надо получить инфу отдельно (getChat).
  $('searchResults').innerHTML = '';
  const ids = r.chat_ids || [];
  if (ids.length === 0) {
    $('searchResults').innerHTML = '<div class="hint">ничего не найдено</div>';
    return;
  }
  for (const cid of ids) {
    const info = await api('/api/chat_info?chat_id=' + cid);
    const title = info.title || ('chat ' + cid);
    const el = document.createElement('div');
    el.className = 'item';
    el.innerHTML = `<span class="title">${title} <span class="id">${cid}</span></span>
      <button>Добавить</button>`;
    el.querySelector('button').onclick = async () => {
      await post('/api/rules/add', {chat_id: cid, title, min_sum: 0, max_sum: 1000000000});
      loadRules();
      $('searchResults').innerHTML = '';
      $('chatQuery').value = '';
    };
    $('searchResults').appendChild(el);
  }
};

$('btnReloadChats').onclick = async () => {
  const btn = $('btnReloadChats');
  btn.disabled = true;
  btn.textContent = 'грузим…';
  await post('/api/reload_chats', {});
  setTimeout(() => {
    btn.disabled = false;
    btn.textContent = 'Перезагрузить список чатов';
    alert('список чатов запрошен — попробуй поиск через 3-5 секунд');
  }, 1500);
};

// ---------- Список правил ----------
async function loadRules() {
  const r = await api('/api/rules');
  $('rulesList').innerHTML = '';
  if (!r.rules.length) { $('rulesList').innerHTML = '<div class="hint">пусто. добавь чат выше.</div>'; return; }
  for (const rule of r.rules) {
    const el = document.createElement('div');
    el.className = 'item';
    el.innerHTML = `<span class="title">${rule.title || 'chat ' + rule.chat_id}
        <span class="id">${rule.chat_id}</span></span>
        <span class="meta">юзеров: ${rule.users.length} · диапазон: ${rule.min_sum}…${rule.max_sum}</span>
        <button class="ghost">Настроить</button>
        <button class="danger">×</button>`;
    el.querySelectorAll('button')[0].onclick = () => openRule(rule);
    el.querySelectorAll('button')[1].onclick = async () => {
      if (!confirm('Удалить правило для ' + (rule.title || rule.chat_id) + '?')) return;
      await post('/api/rules/remove', {chat_id: rule.chat_id});
      loadRules();
    };
    $('rulesList').appendChild(el);
  }
}
loadRules();

// ---------- Модалка правила ----------
let currentRule = null;
function openRule(rule) {
  currentRule = rule;
  $('ruleTitle').textContent = rule.title || ('chat ' + rule.chat_id);
  $('ruleMin').value = rule.min_sum;
  $('ruleMax').value = rule.max_sum;
  renderRuleUsers();
  $('membersList').innerHTML = '';
  $('ruleModal').classList.remove('hidden');
}
$('closeRule').onclick = () => $('ruleModal').classList.add('hidden');

function renderRuleUsers() {
  $('ruleUsers').innerHTML = '';
  if (!currentRule.users.length) { $('ruleUsers').innerHTML = '<div class="hint">пусто — добавь из списка ниже</div>'; return; }
  for (const uid of currentRule.users) {
    const el = document.createElement('div');
    el.className = 'item';
    el.innerHTML = `<span class="title">user <span class="id">${uid}</span></span>
      <button class="danger">×</button>`;
    el.querySelector('button').onclick = async () => {
      await post('/api/rules/remove_user', {chat_id: currentRule.chat_id, user_id: uid});
      currentRule.users = currentRule.users.filter(u => u !== uid);
      renderRuleUsers();
      loadRules();
    };
    $('ruleUsers').appendChild(el);
  }
}

$('btnSaveRange').onclick = async () => {
  const mn = parseInt($('ruleMin').value) || 0;
  const mx = parseInt($('ruleMax').value) || 1000000000;
  await post('/api/rules/range', {chat_id: currentRule.chat_id, min_sum: mn, max_sum: mx});
  currentRule.min_sum = mn; currentRule.max_sum = mx;
  loadRules();
  alert('диапазон сохранён');
};

$('btnLoadMembers').onclick = async () => {
  $('membersList').innerHTML = '<div class="hint">грузим…</div>';
  const info = await api('/api/chat_info?chat_id=' + currentRule.chat_id);
  // Из getChat достаём type — basicGroup или supergroup
  const type = info.type || {};
  let memberIds = [];
  if (type['@type'] === 'chatTypeBasicGroup') {
    const mr = await api('/api/basic_group_members?group_id=' + type.basic_group_id);
    memberIds = (mr.members || []).map(m => m.member_id ? (m.member_id.user_id || 0) : 0).filter(x => x);
  } else if (type['@type'] === 'chatTypeSupergroup') {
    const mr = await api('/api/supergroup_members?supergroup_id=' + type.supergroup_id);
    memberIds = (mr.members || []).map(m => m.member_id ? (m.member_id.user_id || 0) : 0).filter(x => x);
  } else {
    $('membersList').innerHTML = '<div class="hint">тип чата не поддерживает список мемберов</div>';
    return;
  }

  if (!memberIds.length) { $('membersList').innerHTML = '<div class="hint">пусто</div>'; return; }

  $('membersList').innerHTML = '';
  for (const uid of memberIds) {
    const info = await api('/api/user?user_id=' + uid);
    const name = ((info.first_name || '') + ' ' + (info.last_name || '')).trim() || ('user ' + uid);
    const uname = info.usernames && info.usernames.active_usernames && info.usernames.active_usernames[0] ? '@' + info.usernames.active_usernames[0] : '';
    const isChecked = currentRule.users.includes(uid);
    const el = document.createElement('div');
    el.className = 'item';
    el.innerHTML = `<input type="checkbox" ${isChecked ? 'checked' : ''}>
       <span class="title">${name} ${uname ? `<span class="meta">${uname}</span>` : ''} <span class="id">${uid}</span></span>`;
    el.querySelector('input').onchange = async (e) => {
      if (e.target.checked) {
        await post('/api/rules/add_user', {chat_id: currentRule.chat_id, user_id: uid});
        if (!currentRule.users.includes(uid)) currentRule.users.push(uid);
      } else {
        await post('/api/rules/remove_user', {chat_id: currentRule.chat_id, user_id: uid});
        currentRule.users = currentRule.users.filter(u => u !== uid);
      }
      renderRuleUsers();
      loadRules();
    };
    $('membersList').appendChild(el);
  }
};

$('btnManualAdd').onclick = async () => {
  const v = $('manualUser').value.trim();
  if (!v) return;
  let uid = 0;
  if (/^\d+$/.test(v)) {
    uid = parseInt(v);
  } else {
    // считаем что это @username, дёргаем резолв
    const r = await api('/api/resolve_username?u=' + encodeURIComponent(v.replace('@','')));
    // searchPublicChat возвращает объект chat. Для приватных юзеров там type=chatTypePrivate с user_id
    if (r && r.type && r.type['@type'] === 'chatTypePrivate') {
      uid = r.type.user_id;
    } else if (r && r.id && r.id > 0) {
      uid = r.id;  // в личках chat_id == user_id
    } else {
      alert('не нашёл такого username. Попробуй число (user_id) или другое имя.');
      return;
    }
  }
  if (!uid) { alert('не удалось определить user_id'); return; }
  await post('/api/rules/add_user', {chat_id: currentRule.chat_id, user_id: uid});
  if (!currentRule.users.includes(uid)) currentRule.users.push(uid);
  renderRuleUsers();
  $('manualUser').value = '';
  loadRules();
};

// ---------- Авторизация Telegram ----------
function renderAuthStep(state) {
  const host = $('authStep');
  if (state === 5) { host.innerHTML = '<div class="hint">✅ авторизован и готов к работе</div>'; return; }
  if (state === 2) {
    host.innerHTML = `<div class="row"><input id="authPhone" placeholder="+15551234567"><button id="authPhoneBtn">Отправить номер</button></div>
      <p class="hint">TDLib отправит код в Telegram.</p>`;
    $('authPhoneBtn').onclick = () => post('/api/auth/phone', {phone: $('authPhone').value});
    return;
  }
  if (state === 3) {
    host.innerHTML = `<div class="row"><input id="authCode" placeholder="код из Telegram"><button id="authCodeBtn">Отправить код</button></div>`;
    $('authCodeBtn').onclick = () => post('/api/auth/code', {code: $('authCode').value});
    return;
  }
  if (state === 4) {
    host.innerHTML = `<div class="row"><input id="authPass" type="password" placeholder="облачный пароль (2FA)"><button id="authPassBtn">Войти</button></div>`;
    $('authPassBtn').onclick = () => post('/api/auth/password', {password: $('authPass').value});
    return;
  }
  host.innerHTML = `<div class="hint">состояние: ${AUTH_LABELS[state] || '?'} — ждём TDLib…</div>`;
}

// ---------- настройки ----------
$('btnSaveText').onclick = () => post('/api/response_text', {text: $('responseText').value});
$('btnSavePass').onclick = async () => {
  const np = $('newWebPass').value;
  if (!np || np.length < 4) { alert('минимум 4 символа'); return; }
  await post('/api/set_web_pass', {password: np});
  alert('пароль изменён — обнови страницу, браузер спросит заново.');
};
