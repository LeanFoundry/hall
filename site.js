const root = document.documentElement, button = document.getElementById('toggle'), wide = matchMedia('(min-width:1100px)');
const say = () => button.setAttribute('aria-expanded', root.classList.contains('nav-open'));
say();
button.onclick = () => { root.classList.toggle('nav-open'); say(); };
const close = () => { if (!wide.matches) { root.classList.remove('nav-open'); say(); } };
wide.onchange = close;
document.getElementById('side').onclick = e => { if (e.target.closest('a')) close(); };
onkeydown = e => { if (e.key === 'Escape' && !wide.matches && root.classList.contains('nav-open')) { close(); button.focus(); } };

// The height of the bar
const won = document.getElementById('won'), what = document.getElementById('wonwhat'), demo = document.querySelector('.try .wb');
for (const r of document.querySelectorAll('.pick input')) r.onchange = () => {
  const n = 48 - r.value;
  demo.parentElement.style.setProperty('--h', `calc(${r.value}*var(--u))`);
  demo.parentElement.style.setProperty('--gain', Math.max(n, 0));
  document.getElementById('gaintext').hidden = n <= 0;
  won.textContent = n > 0 ? 'More room for your apps' : n < 0 ? 'Less room for your apps' : 'The same room for your apps';
  what.textContent = n > 0 ? 'while the taskbar is always visible' : n < 0 ? 'than with the Windows taskbar' : 'as with the Windows taskbar';
  document.getElementById('gained').textContent = n;
};

// Sums: numbers, + - * / and brackets
function work(text) {
  const s = text.replace(/\s/g, ''); let i = 0;
  const add = () => { let v = times(); while (s[i] === '+' || s[i] === '-') v = s[i++] === '+' ? v + times() : v - times(); return v; };
  const times = () => { let v = one(); while (s[i] === '*' || s[i] === '/') v = s[i++] === '*' ? v * one() : v / one(); return v; };
  const one = () => {
    if (s[i] === '-') { i++; return -one(); }
    if (s[i] === '(') { i++; const v = add(); if (s[i++] !== ')') throw 0; return v; }
    const d = /^\d+(\.\d+)?/.exec(s.slice(i)); if (!d) throw 0;
    i += d[0].length; return +d[0];
  };
  const v = add(); if (i < s.length || !isFinite(v)) throw 0;
  return v;
}

// The search: sample names, the earliest match first
const ICON = { app: '<rect x="2" y="3" width="20" height="18" rx="3" fill="#4cc2ff"/><path d="M2 8h20" stroke="#1c1c1c" stroke-width="2"/>', dir: '<path d="M2 5h7l2 2h11v13H2z" fill="#ffc83d"/><path d="M2 10h20v10H2z" fill="#ffd978"/>', pic: '<rect x="2" y="3" width="20" height="18" rx="2" fill="#dfe9e3"/><path d="m3 19 6-7 4 4 3-3 5 6z" fill="#2f7a60"/><circle cx="16" cy="8" r="2" fill="#e0a030"/>', doc: '<path d="M5 2h10l5 5v15H5z" fill="#e9edf5"/><path d="M8 11h9M8 15h9M8 19h5" stroke="#4a78b5" stroke-width="1.6"/>', sum: '<rect x="4" y="2" width="16" height="20" rx="2" fill="none" stroke="#fff" stroke-width="2"/><path d="M8 7h8M8 12h1M12 12h1M16 12h.1M8 17h1M12 17h1M16 17h.1" stroke="#fff" stroke-width="2"/>' };
const FILES = [['app', 'Paint', 'App'], ['app', 'Notepad', 'App'], ['app', 'Calculator', 'App'], ['app', 'Settings', 'App'], ['dir', 'Pictures', 'C:\\Users\\Sam'], ['dir', 'Documents', 'C:\\Users\\Sam'], ['dir', 'Projects', 'D:\\'], ['dir', 'Music', 'D:\\'], ['pic', 'pine-forest.jpg', 'D:\\Photos\\2026'], ['pic', 'picnic.jpg', 'D:\\Photos\\2026'], ['pic', 'lake-morning.jpg', 'D:\\Photos\\2026'], ['doc', 'pizza-recipe.docx', 'C:\\Users\\Sam\\Documents'], ['doc', 'budget-2027.xlsx', 'C:\\Users\\Sam\\Documents'], ['doc', 'house-plan.pdf', 'D:\\Projects'], ['doc', 'travel-list.txt', 'D:\\Projects']];
const find = document.getElementById('find'), found = document.getElementById('found');
const row = (kind, name, where) => {
  const li = document.createElement('li'), small = document.createElement('small');
  li.innerHTML = `<svg viewBox="0 0 24 24" aria-hidden="true">${ICON[kind]}</svg>`;
  small.textContent = where; li.append(name, small); return li;
};
function show() {
  const q = find.value.trim().toLowerCase(); let rows = [];
  if (/[-+*/]/.test(q)) try { rows = [row('sum', '= ' + +work(q).toFixed(8), 'Enter copies the result')]; } catch {}
  if (q && !rows.length) rows = FILES.map(f => [f[1].toLowerCase().indexOf(q), f]).filter(x => x[0] >= 0).sort((a, b) => a[0] - b[0]).slice(0, 5).map(x => row(...x[1]));
  if (q && !rows.length) { const li = document.createElement('li'); li.textContent = 'No sample file has that name'; rows = [li]; }
  found.replaceChildren(...rows);
}
find.oninput = show; show();

for (const copy of document.querySelectorAll('.copy')) copy.onclick = async () => {
  const text = copy.parentElement.querySelector('code');
  try { await navigator.clipboard.writeText(text.textContent); copy.textContent = 'Copied'; }
  catch { getSelection().selectAllChildren(text); copy.textContent = 'Selected, press Ctrl+C'; }
  setTimeout(() => copy.textContent = 'Copy', 2500);
};
