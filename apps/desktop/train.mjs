#!/usr/bin/env node
// Uses the page host as a person would, through the window's own protocol: opens pages, waits, scrolls, points,
// clicks, types, resizes, reloads. profile.sh records what the engine does meanwhile.
//
//   BB_LAB=lab node apps/desktop/train.mjs PAGEHOST [--jobs 4] [--list]
//
// So that our measurements stay honest, nothing that is timed is used here: no script or library of bench/js, no
// tests/bench page, no "huge" page, and none of the pages compare-builds.py takes (every 5th by path). --list prints
// the pages and stops.
import { spawn } from 'node:child_process';
import path from 'node:path';
import { generate } from '../../tests/corpus/generate.mjs';
import { serve } from '../../tests/lab/server.mjs';

const args = process.argv.slice(2), bin = args[0], option = (name, or) => args.includes(name) ? args[args.indexOf(name) + 1] : or;
const OPEN = 1, CLICK = 2, MOVE = 3, WHEEL = 4, KEY = 5, RELOAD = 8, TEXT = 9, LOADING = 4;

// Small programs as pages have them: one that filters a list while you type, a feed, and a form.
const style = `*{box-sizing:border-box}body{margin:0;font:16px/1.5 system-ui,sans-serif;color:#223}header{position:sticky;top:0;display:flex;gap:12px;padding:12px;background:#fff;border-bottom:1px solid #dde}
input,select,textarea{font:inherit;padding:8px;border:1px solid #aab;border-radius:6px}main{max-width:960px;margin:auto;padding:16px}.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(220px,1fr));gap:14px}
.item{padding:12px;border-radius:10px;box-shadow:0 1px 4px #0003;transition:transform .2s}.item:hover{transform:translateY(-2px)}.item mark{background:#fe8}.tag{display:inline-block;padding:0 8px;border-radius:9px;background:#eef;font-size:12px}
.bad{border-color:#c33;outline:1px solid #c33}.note{color:#667}@media(max-width:600px){header{flex-wrap:wrap}.grid{grid-template-columns:1fr}}`;
const WORDS = 'river stone market window garden silver morning paper station harbor cotton engine winter letter bridge copper'.split(' ');
const shell = (title, head, body, script) => `<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content="width=device-width"><title>${title}</title><style>${style}</style>
<header>${head}</header><main>${body}</main><script type=module>${script}</script></html>`;
const APPS = {
  '/_train/filter.html': shell('Products', '<input id=q size=30 placeholder=Search><select id=by><option>name<option>price</select><span id=count class=note></span>', '<div id=list class=grid></div>', `
const words=${JSON.stringify(WORDS)};
class Product{#stock;constructor(id){this.id=id;this.name=[id*7,id*3+1,id*11].map(n=>words[n%words.length]).join(' ');this.price=Math.round((id*37%200)*99)/100;this.tags=new Set([words[id%5],words[id%9]]);this.#stock=id%4}get available(){return this.#stock>0}}
const all=Array.from({length:260},(_,i)=>new Product(i)),q=document.querySelector('#q'),by=document.querySelector('#by'),list=document.querySelector('#list');
const money=n=>n.toFixed(2).replace('.',','),clean=s=>s.replace(/[&<>"]/g,c=>'&#'+c.charCodeAt(0)+';');
const mark=(s,t)=>t?clean(s).replace(new RegExp(t.replace(/[^a-z0-9 ]/gi,''),'gi'),m=>'<mark>'+m+'</mark>'):clean(s);
function show(){const t=q.value.trim().toLowerCase();let found=all.filter(p=>p.name.includes(t)||[...p.tags].some(x=>x.startsWith(t)));
 found=[...found].sort(by.value==='price'?(a,b)=>a.price-b.price:(a,b)=>a.name.localeCompare(b.name));
 list.innerHTML=found.slice(0,90).map(({id,name,price,tags,available})=>\`<article class="item" data-id="\${id}"><h3>\${mark(name,t)}</h3><p>\${money(price)} EUR \${available?'':'<em>sold out</em>'}</p>\${[...tags].map(x=>\`<span class="tag">\${x}</span>\`).join(' ')}</article>\`).join('');
 document.querySelector('#count').textContent=found.length+' of '+all.length;
 const groups={};for(const p of found){const k=p.name[0];(groups[k]??=[]).push(p)}history.replaceState({t,n:Object.keys(groups).length},'')}
let timer;q.addEventListener('input',()=>{document.title=q.value;clearTimeout(timer);timer=setTimeout(show,20)});by.addEventListener('change',show);
list.addEventListener('click',e=>{const a=e.target.closest('.item');if(a){a.classList.toggle('open');a.append(Object.assign(document.createElement('p'),{className:'note',textContent:'Chosen '+a.dataset.id}))}});show();`),
  '/_train/feed.html': shell('News', '<input id=q size=24 placeholder=Comment><strong>News</strong><button id=send>Send</button>', '<section id=feed></section><p id=end class=note>More</p>', `
const feed=document.querySelector('#feed'),q=document.querySelector('#q'),seen=new Map();let page=0,busy=false;
const el=(tag,props={},...kids)=>{const n=document.createElement(tag);for(const[k,v]of Object.entries(props))k in n?n[k]=v:n.setAttribute(k,v);n.append(...kids);return n};
async function more(){if(busy||page>=8)return;busy=true;try{const r=await fetch('/_train/posts.json?page='+page++);if(!r.ok)throw new Error(r.status);const{posts}=await r.json();const part=document.createDocumentFragment();
 for(const{id,title,text,at,likes=0,...rest}of posts){if(seen.has(id))continue;seen.set(id,{title,...rest});part.append(el('article',{className:'item',id:'p'+id},el('h2',{},title),el('time',{className:'note'},new Date(at).toISOString().slice(0,16).replace('T',' ')),el('p',{},text),el('button',{className:'like',onclick(){this.textContent='Likes '+(likes+1)}},'Likes '+likes)))}
 feed.append(part)}catch(e){document.querySelector('#end').textContent=String(e)}finally{busy=false}}
new IntersectionObserver(l=>{if(l.some(x=>x.isIntersecting))more()},{rootMargin:'400px'}).observe(document.querySelector('#end'));
addEventListener('scroll',()=>{for(const a of feed.children){const r=a.getBoundingClientRect();a.style.opacity=r.bottom<0||r.top>innerHeight?'.8':'1'}},{passive:true});
q.addEventListener('input',()=>{document.title=q.value});document.querySelector('#send').addEventListener('click',()=>{if(q.value){feed.prepend(el('article',{className:'item'},q.value));q.value=''}});more();`),
  '/_train/form.html': shell('Order', '<input id=q size=26 placeholder="Full name"><output id=sum class=note></output>', '<form id=f class=grid></form><textarea id=t rows=8 cols=60></textarea><div id=view></div>', `
const fields=['street','city','code','phone','mail','company'],f=document.querySelector('#f'),q=document.querySelector('#q'),t=document.querySelector('#t');
const rules={code:/^\\d{4,5}$/,phone:/^\\+?[\\d ]{6,}$/,mail:/^[^@\\s]+@[^@\\s]+\\.\\w+$/};f.innerHTML=fields.map(n=>'<label>'+n+'<br><input name="'+n+'"></label>').join('');
const state=new Proxy({},{set(o,k,v){o[k]=v;draw();return true}});
function draw(){const bad=fields.filter(n=>rules[n]&&state[n]&&!rules[n].test(state[n]));for(const i of f.elements)i.classList.toggle('bad',bad.includes(i.name));
 document.querySelector('#sum').value=JSON.stringify({...state,bad}).length+' letters';let out='';for(const line of t.value.split('\\n')){const m=/^(#+) (.*)/.exec(line);out+=m?\`<h\${m[1].length}>\${m[2]}</h\${m[1].length}>\`:\`<p>\${line.replace(/\\*(\\w+)\\*/g,'<b>$1</b>')}</p>\`}document.querySelector('#view').innerHTML=out}
document.addEventListener('input',e=>{document.title=e.target.value;state[e.target.name||e.target.id]=e.target.value});t.value='# Notes\\n'+Array.from({length:30},(_,i)=>'Line *'+i+'* of the order').join('\\n');draw();`),
};
const posts = (page) => JSON.stringify({ posts: Array.from({ length: 12 }, (_, i) => { const id = page * 12 + i, w = (n) => WORDS[(id * 5 + n * 3) % WORDS.length]; return { id, title: `${w(1)} ${w(2)} ${w(3)}`, text: Array.from({ length: 45 }, (_, n) => w(n + (n >> 3))).join(' '), at: 1.7e12 + id * 36e5, likes: id % 9, author: { name: w(4), langs: ['en', 'de'] } }; }) });

class Tab {
  constructor() {
    this.child = spawn(bin, ['serve'], { stdio: ['pipe', 'pipe', 'inherit'] }); this.got = []; this.size = 0; this.view = [1280, 800];
    this.gone = new Promise((ok) => this.child.on('close', ok)); this.child.stdin.on('error', () => {});
    this.child.stdout.on('data', (b) => { this.got.push(b); this.size += b.length; this.wake?.(); }); this.child.on('close', () => { this.dead = true; this.wake?.(); });
  }
  async read(n) {
    while (this.size < n) { if (this.dead) throw Error('the page host is gone'); await new Promise((ok) => { this.wake = ok; }); }
    const all = Buffer.concat(this.got), rest = all.subarray(n); this.got = [rest]; this.size = rest.length; return all.subarray(0, n);
  }
  async ask(op, x = 0, y = 0, delta = 0, text = '') {
    const t = Buffer.from(text), b = Buffer.alloc(32); [op, ...this.view, 96].forEach((v, i) => b.writeUInt32LE(v, i * 4)); [x, y, delta, t.length].forEach((v, i) => b.writeInt32LE(v, 16 + i * 4));
    this.child.stdin.write(Buffer.concat([b, t]));
    const h = await this.read(24), [w, hh, flags, ...lens] = [0, 4, 8, 12, 16, 20].map((i) => h.readUInt32LE(i));
    const words = await this.read(lens[0] + lens[1] + lens[2]); if (w) await this.read(w * hh * 4);
    if (w) this.pictures = (this.pictures || 0) + 1;
    return { loading: !!(flags & LOADING), title: words.subarray(lens[0], lens[0] + lens[1]).toString(), error: words.subarray(lens[0] + lens[1]).toString() };
  }
  async rest(ms, settled) { const end = Date.now() + ms; while (Date.now() < end) if (!(await this.ask(0)).loading && settled) break; }
}

async function visit(tab, { url, view, type }) {
  tab.view = view;
  const { error } = await tab.ask(OPEN, 0, 0, 0, url); if (error) throw Error(error);
  await tab.rest(15000, true); await tab.rest(150);
  const [w, h] = view;
  if (type) {
    await tab.ask(CLICK, 60, 30);
    for (const c of type) { await tab.ask(TEXT, 0, 0, 0, c); await tab.ask(0); }
    await tab.rest(80); const { title } = await tab.ask(0); if (title !== type) throw Error(`typed "${type}", the page saw "${title}"`);
    for (let i = 0; i < 3; i++) await tab.ask(KEY, 0, 0, 0, 'Backspace');
    await tab.ask(KEY, 0, 0, 0, 'Tab'); await tab.rest(80);
  }
  for (let i = 0; i < 12; i++) { await tab.ask(WHEEL, w / 2, h / 2, i < 9 ? 120 : -240); await tab.ask(MOVE, (w * (i % 4 + 1)) / 5 | 0, (h * (i % 3 + 1)) / 4 | 0); await tab.ask(0); }
  if (type) { await tab.ask(CLICK, w / 2 | 0, h / 2 | 0); await tab.rest(60); tab.view = [Math.round(w * 0.6), h]; await tab.rest(60); tab.view = view; await tab.ask(RELOAD); await tab.rest(8000, true); }
}

const pages = generate().pages.toSorted((a, b) => (a.path < b.path ? -1 : 1));
// Whole sites count most, then a sample of everything that pages are made of.
const picked = pages.filter((p, i) => i % 5 && !p.path.startsWith('/gen/huge/') && (p.path.startsWith('/gen/site-') ? i % 2 : i % 6 === 1));
if (args.includes('--list')) { console.log(picked.map((p) => p.path).join('\n')); process.exit(0); }
const site = await serve(), { default: http } = await import('node:http');
const own = http.createServer((q, r) => {
  const u = new URL(q.url, 'http://x'), page = APPS[u.pathname];
  r.writeHead(page || u.pathname.endsWith('.json') ? 200 : 404, { 'content-type': page ? 'text/html; charset=utf-8' : 'application/json' }); r.end(page || posts(+u.searchParams.get('page')));
});
await new Promise((ok) => own.listen(0, '127.0.0.1', ok));
const jobs = Number(option('--jobs', 4)), work = picked.map((p) => ({ url: site.url(p), view: [p.width, Math.min(p.height || 800, 1000)] }));
for (const view of [[1280, 800], [1600, 900], [420, 800]]) for (const [name, type] of [['filter', 'garden st'], ['feed', 'What a nice morning'], ['form', 'Ada Example']])
  work.splice(Math.floor(work.length * Math.abs(Math.sin(work.length))), 0, { url: `http://127.0.0.1:${own.address().port}/_train/${name}.html`, view, type });
let failed = 0, done = 0, pictures = 0;
await Promise.all(Array.from({ length: jobs }, async () => {
  while (work.length) {
    const tab = new Tab();
    // A tab sees a few pages, as real ones do. It ends by itself, which is when it writes its profile.
    for (const job of work.splice(0, 8)) try { const t = Date.now(); await visit(tab, job); done++; if (Date.now() - t > 20000 || done % 40 === 0) console.log(`${done} done, ${path.basename(job.url)} took ${Date.now() - t} ms`); } catch (e) { failed++; console.error(path.basename(job.url), String(e.message).slice(0, 200)); if (failed > 10 && !done) process.exit(1); if (tab.dead) break; }
    pictures += tab.pictures || 0; tab.child.stdin.end(); await tab.gone;
  }
}));
console.log(`${done} pages, ${pictures} pictures, ${failed} failed`);
process.exit(failed > done / 20 || !pictures ? 1 : 0);
