"""The pages both browsers open, made here so they never change, and a server for them on this machine.

Every page tells the server when it is done by asking for a picture (`/mark`). The server notes the time on Windows'
performance counter, so "finished" means the same thing, on the same clock, for every browser.
Every 127.0.0.x is a site of its own to a browser, which lets each tab be another site without any names to look up."""
import http.server, json, multiprocessing, os, random, struct, threading, time, urllib.parse, zlib

WORDS = ('river stone quiet market signal window harbour letter engine garden winter paper bridge silver morning table '
         'number forest answer travel copper island method candle record summer people simple carry between always under '
         'because several could about their which another through little after before found place small turned').split()
MARK = '''<script>
function mark(name, value) {
  new Image().src = '/mark?name=' + name + '&id=' + encodeURIComponent(location.search.slice(1)) + '&w=' + innerWidth + '&h=' + innerHeight +
    (value === undefined ? '' : '&value=' + encodeURIComponent(JSON.stringify(value)))
}
</script>'''
LOADED = '<script>addEventListener("load", function () { setTimeout(function () { mark("finished") }, 0) })</script>'


def page(title, style, body, done=LOADED):
    return ('<!doctype html><html lang="en"><head><meta charset="utf-8"><title>%s</title><style>%s</style>%s%s</head><body>%s</body></html>'
            % (title, style, MARK, done, body)).encode()


def text(r, n):
    return ' '.join(r.choice(WORDS) for _ in range(n)).capitalize() + '.'


def png(w, h, seed):
    """A smooth picture with a little grain, so it packs about as well as a photo saved as PNG."""
    r = random.Random(seed)
    a, b, c = (r.randrange(1, 4) for _ in range(3))
    grain = r.randbytes(w * 3 + 977)
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        g = y * 131 % 977
        for x in range(w):
            i = g + x * 3
            rows += bytes(((x * a // 4 + y + (grain[i] & 7)) & 255, (x + y * b // 2 + (grain[i + 1] & 7)) & 255, (x * c // 3 + 90 + (grain[i + 2] & 7)) & 255))
    chunk = lambda k, d: struct.pack('>I', len(d)) + k + d + struct.pack('>I', zlib.crc32(k + d))
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>2I5B', w, h, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(bytes(rows), 6)) + chunk(b'IEND', b'')


def article():
    r = random.Random(1)
    b = ['<main><h1>A long article</h1>']
    for s in range(60):
        b.append('<h2 id="s%d">%s</h2>' % (s, text(r, 4)))
        for _ in range(6):
            b.append('<p>%s <a href="#s%d">%s</a> <em>%s</em> %s</p>' % (text(r, 40), r.randrange(60), text(r, 3), text(r, 4), text(r, 30)))
        if s % 6 == 0: b.append('<figure><img src="/picture/%d.png" width="480" height="300" alt=""><figcaption>%s</figcaption></figure>' % (s // 6, text(r, 9)))
        if s % 5 == 0: b.append('<table>%s</table>' % ''.join('<tr>%s</tr>' % ''.join('<td>%d</td>' % r.randrange(9999) for _ in range(6)) for _ in range(12)))
    return page('Article', 'body{font:16px/1.6 sans-serif;margin:0;color:#222}main{max-width:760px;margin:auto;padding:24px}a{color:#06c}'
                'table{border-collapse:collapse;width:100%}td{border:1px solid #ccc;padding:4px 8px}figure{margin:24px 0}', ''.join(b) + '</main>')


def styles():
    r = random.Random(2)
    css = ['*{box-sizing:border-box}body{font:14px/1.4 sans-serif;margin:0;background:#f4f4f6}.grid{display:grid;grid-template-columns:repeat(4,1fr);gap:16px;padding:16px}'
           '.card{display:flex;flex-direction:column;border-radius:12px;padding:14px;background:#fff;box-shadow:0 2px 8px rgba(0,0,0,.15)}'
           '.row{display:flex;justify-content:space-between;align-items:center}.tag{border-radius:9px;padding:2px 8px;color:#fff}']
    for i in range(4000):
        css.append(r.choice(['.grid .card.k%d > .row .tag{background:hsl(%d,60%%,45%%)}', '.k%d:hover .tag{opacity:.%d}', '.card.k%d:nth-child(3n+1) p{color:hsl(%d,30%%,30%%)}',
                             'section .k%d p + p{padding-left:%dpx}', '.k%d{background:linear-gradient(%ddeg,#fff,#eef)}']) % (i % 800, r.randrange(10, 60)))
    cards = ''.join('<div class="card k%d"><div class="row"><b>%s</b><span class="tag">%d</span></div><p>%s</p><p>%s</p></div>' % (i, text(r, 2), i, text(r, 12), text(r, 8)) for i in range(800))
    return page('Styles', ''.join(css), '<section class="grid">%s</section>' % cards)


def pictures():
    return page('Pictures', 'body{margin:0;background:#111}.all{display:grid;grid-template-columns:repeat(4,1fr);gap:8px;padding:8px}img{width:100%;display:block}',
                '<div class="all">%s</div>' % ''.join('<img src="/picture/%d.png" width="480" height="300" alt="">' % i for i in range(60)))


def app():
    """A list with a few thousand entries that is built, sorted, filtered and built again, after a big bundle of code most of which never runs."""
    r = random.Random(3)
    bundle = ''.join('function part%d(a,b){var o={id:%d,name:"%s",on:function(x){return x?a+x:b}};if(a>%d){for(var i=0;i<b;i++)o["k"+i]=i*a;return Object.keys(o).length}return o.on(b)}\n'
                     % (i, i, text(r, 5), r.randrange(100)) for i in range(4000))
    code = '''
var used = 0; for (var i = 0; i < 200; i++) used += window["part" + i * 20](i, 6);
var words = %s, seed = 7;
function next(n) { seed = (seed * 1103515245 + 12345) %% 2147483648; return seed %% n }
var items = []; for (var i = 0; i < 1500; i++) items.push({ id: i, name: words[next(words.length)] + " " + words[next(words.length)], price: next(10000) / 100, tags: [words[next(9)], words[next(9)]] });
var list = document.getElementById("list"), count = document.getElementById("count");
function row(x) {
  var li = document.createElement("li"), b = document.createElement("b"), s = document.createElement("span");
  li.className = "item " + x.tags.join(" "); li.dataset.id = x.id; b.textContent = x.name; s.textContent = x.price.toFixed(2);
  li.appendChild(b); li.appendChild(s); li.addEventListener("click", function () { x.price++; show(items) }); return li }
function show(xs) { var f = document.createDocumentFragment(); xs.forEach(function (x) { f.appendChild(row(x)) }); list.textContent = ""; list.appendChild(f); count.textContent = xs.length + " of " + items.length + ", " + list.offsetHeight + " high" }
var steps = [
  function () { show(items) },
  function () { items.sort(function (a, b) { return a.price - b.price }); show(items) },
  function () { show(items.filter(function (x) { return /r/.test(x.name) && x.tags.indexOf("stone") < 0 })) },
  function () { items.sort(function (a, b) { return a.name < b.name ? -1 : a.name > b.name ? 1 : a.id - b.id }); show(items) },
  function () { list.querySelectorAll(".river b").forEach(function (b) { b.classList.add("hot") }); count.textContent += " " + used } ];
function go() { var s = steps.shift(); if (s) { s(); setTimeout(go, 0) } else mark("finished") }
setTimeout(go, 0)''' % json.dumps(WORDS)
    return page('App', 'body{font:14px sans-serif;margin:0}header{padding:12px;background:#223;color:#fff}ul{list-style:none;margin:0;padding:0}.item{display:flex;justify-content:space-between;padding:6px 12px;border-bottom:1px solid #ddd}.hot{color:#c22}',
                '<header><h1>Shop</h1><p id="count">Loading</p></header><ul id="list"></ul><script src="/bundle.js"></script><script>%s</script>' % code, ''), bundle.encode()


def redraw():
    """A click gives every one of a thousand boxes another colour and size."""
    return page('Redraw', 'body{margin:0;font:12px sans-serif}#all{display:flex;flex-wrap:wrap}.b{width:38px;height:20px;margin:1px;border-radius:5px;background:#37c;color:#fff}.on .b{width:30px;height:24px;background:#c43}',
                '<div id="all">%s</div><script>addEventListener("click",function(){document.body.classList.toggle("on")})</script>' % ''.join('<div class="b">%d</div>' % i for i in range(1000)))


SMALL = page('Small', 'body{font:16px sans-serif;margin:40px}', '<h1>Hello</h1><p>A small page with <a href="#">a link</a>.</p>')


def watch_speedometer(html):
    """Speedometer as it is, plus a script that reads its own result from the page and sends it here."""
    return html.replace(b'</body>', MARK.encode() + b'''<script>setInterval(function () {
  var n = document.getElementById("result-number"), v = n && parseFloat(n.textContent)
  if (v > 0 && !window.told) { window.told = true; mark("speedometer", v) } }, 500)
addEventListener("error", function (e) { if (!window.failed) { window.failed = true; mark("error", String(e.message)) } })</script></body>''')


def files():
    here = os.path.dirname(os.path.abspath(__file__))
    shop, bundle = app()
    out = {'/article': article(), '/styles': styles(), '/pictures': pictures(), '/app': shop, '/redraw': redraw(), '/small': SMALL, '/bundle.js': bundle}
    out['/js'] = page('JavaScript', '', '<p>Counting</p><script>%s</script>' % open(os.path.join(here, 'tests.js'), encoding='utf-8').read(), '')
    return out


def serve(hosts, marks, ready, speedometer):
    known = files()
    images = {}

    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'
        disable_nagle_algorithm = True
        def log_message(self, *a): pass

        def do_GET(self):
            now = time.perf_counter()
            url = urllib.parse.urlsplit(self.path)
            path, kind, body = url.path, 'text/html; charset=utf-8', None
            if path == '/mark':
                q = dict(urllib.parse.parse_qsl(url.query))
                marks.put({'name': q.get('name'), 'id': q.get('id'), 'at': now, 'view': [q.get('w'), q.get('h')], 'value': json.loads(q.get('value', 'null'))})
                kind, body = 'image/png', DOT
            elif path.startswith('/picture/'): kind, body = 'image/png', images.get(path)
            elif path.startswith('/speedometer/') and speedometer:
                f = os.path.realpath(os.path.join(speedometer, urllib.parse.unquote(path[13:]) or 'index.html'))
                if os.path.isdir(f): f = os.path.join(f, 'index.html')
                if f.startswith(os.path.realpath(speedometer) + os.sep) and os.path.isfile(f):
                    with open(f, 'rb') as h: body = h.read()
                    kind = KINDS.get(os.path.splitext(f)[1], 'application/octet-stream')
                    if path[13:] in ('', 'index.html'): body = watch_speedometer(body)
            else:
                body = known.get(path)
                if path.endswith('.js'): kind = 'text/javascript'
            self.send_response(200 if body is not None else 404)
            self.send_header('Content-Type', kind)
            self.send_header('Content-Length', str(len(body or b'')))
            self.send_header('Cache-Control', 'no-store')
            self.end_headers()
            self.wfile.write(body or b'')

    class Server(http.server.ThreadingHTTPServer):
        request_queue_size = 128
        def handle_error(self, *a): pass

    DOT = png(1, 1, 0)
    for i in range(60): images['/picture/%d.png' % i] = png(480, 300, i)
    first = Server((hosts[0], 0), Handler)
    port = first.server_address[1]
    for s in [first] + [Server((h, port), Handler) for h in hosts[1:]]: threading.Thread(target=s.serve_forever, daemon=True).start()
    ready.put((port, {k: len(v) for k, v in known.items()}))
    threading.Event().wait()


KINDS = {'.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.mjs': 'text/javascript', '.css': 'text/css', '.svg': 'image/svg+xml', '.png': 'image/png',
         '.json': 'application/json', '.woff2': 'font/woff2', '.ico': 'image/x-icon'}


class Site:
    """The server in a process of its own, so answering one browser never waits for the code that times it."""
    def __init__(self, hosts=1, speedometer=None):
        self.hosts = ['127.0.0.%d' % (i + 1) for i in range(hosts)]
        self.marks, ready = multiprocessing.Queue(), multiprocessing.Queue()
        self.p = multiprocessing.Process(target=serve, args=(self.hosts, self.marks, ready, speedometer), daemon=True)
        self.p.start()
        self.port, self.sizes = ready.get(timeout=120)
        self.n = 0

    def url(self, path, host=0, query=''):
        """An address nobody asked for before, and the name its marks will carry."""
        self.n += 1
        mark = '%srun=%d' % (query + '&' if query else '', self.n)
        return 'http://%s:%d/%s?%s' % (self.hosts[host], self.port, path, mark), mark

    def mark(self, id, name='finished', wait=0):
        """The mark of that page if it is there, or nothing. Marks of earlier pages are dropped."""
        end = time.perf_counter() + wait
        while True:
            try: m = self.marks.get(timeout=max(0, end - time.perf_counter())) if wait else self.marks.get_nowait()
            except Exception: return None
            if m['id'] == id and m['name'] == name: return m
            if m['id'] == id and m['name'] == 'error': raise RuntimeError('the page failed: %s' % m['value'])

    def close(self): self.p.terminate()
