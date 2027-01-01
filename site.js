const root = document.documentElement, button = document.getElementById('toggle'), wide = matchMedia('(min-width:1100px)');
const say = () => button.setAttribute('aria-expanded', root.classList.contains('nav-open'));
if (wide.matches) root.classList.add('nav-open');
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
  demo.style.setProperty('--h', r.value + 'px');
  won.textContent = n ? Math.abs(n) + ' pixels' : 'As much';
  what.textContent = n > 0 ? 'more for your windows' : n < 0 ? 'less for your windows' : 'as with the Windows taskbar';
};

// Sums: numbers, + - * / and brackets
const sum = document.getElementById('sum'), result = document.getElementById('result');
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
sum.oninput = () => { try { result.textContent = +work(sum.value).toFixed(8); } catch { result.textContent = 'Not a sum yet'; } };

for (const copy of document.querySelectorAll('.copy')) copy.onclick = async () => {
  const text = copy.parentElement.querySelector('code');
  try { await navigator.clipboard.writeText(text.textContent); copy.textContent = 'Copied'; }
  catch { getSelection().selectAllChildren(text); copy.textContent = 'Selected, press Ctrl+C'; }
  setTimeout(() => copy.textContent = 'Copy', 2500);
};
