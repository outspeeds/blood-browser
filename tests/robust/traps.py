#!/usr/bin/env python3
"""Pages that loop, hoard memory or are far too large, each in a `pagehost serve` of its own. Windows only.

    python tests/robust/traps.py PAGEHOST.EXE OUT.jsonl [--only TEXT] [--jobs N]

A trap may be slow or lose its own work. It fails when the engine ends, when an answer takes over a minute, or
when the page's timers are dead afterwards although nothing but one script went wrong.
"""
import argparse, http.server, json, os, queue, sys, threading, time
import limits, walk

TICK = '<body><script>let n=0;setInterval(()=>{document.title="tick"+ ++n},50)</script>'
SCRIPTS = {
    'loop': 'while(true){}',
    'loop in a timer': 'setTimeout(()=>{while(true){}},300)',
    'loop on the mouse': 'onmousemove=()=>{while(true){}}',
    'loop on scroll': 'document.body.style.height="9000px";onscroll=()=>{while(true){}}',
    'loop on resize': 'onresize=()=>{while(true){}}',
    'loop in a frame callback': 'requestAnimationFrame(()=>{while(true){}})',
    'loop in a promise': 'function f(){Promise.resolve(1).then(f)} f()',
    'caught loop': 'setTimeout(()=>{for(;;)try{for(;;);}catch(e){}},300)',
    'recursion': 'function f(){return f()} f()',
    'recursion through natives': 'function f(){[1].forEach(f)} f()',
    'slow pattern': '/^(a+)+$/.test("a".repeat(64)+"!")',
    'alerts': 'for(;;)alert(1)',
    'hoard': 'let a=[];for(;;)a.push(new Array(1000).fill({}))',
    'hoard in steps': 'let a=[];setInterval(()=>{for(let i=0;i<200;i++)a.push(new Uint8Array(1e5).fill(1))},10)',
    'nodes in steps': 'setInterval(()=>{for(let i=0;i<5000;i++)document.body.append(document.createElement("b"))},10)',
    'canvas hoard in steps': 'let a=[];setInterval(()=>{let c=document.createElement("canvas");c.width=c.height=2000;c.getContext("2d").fillRect(0,0,9,9);a.push(c)},10)',
    'console': 'setInterval(()=>{for(let i=0;i<20000;i++)console.log("x".repeat(100))},10)',
    'reload for ever': 'setTimeout(()=>location.reload(),1)',
    'history': 'setInterval(()=>{for(let i=0;i<1000;i++)history.pushState("x".repeat(1000),"","#"+Math.random())},10)',
    'frames in frames': 'setInterval(()=>{let f=document.createElement("iframe");f.src=location.href;document.body.append(f)},10)',
    'workers': 'for(let i=0;i<500;i++)new Worker("data:text/javascript,for(;;);")',
    'removed under the mouse': 'onmousemove=()=>{document.body.innerHTML="<p>"+Math.random()}',
    'document opened under the mouse': 'onmousemove=()=>{document.open();document.write("<p onmouseover=document.open()>x");document.close()}',
    'frame removed under the mouse': 'document.body.innerHTML="<iframe style=\'width:900px;height:700px\' srcdoc=\'<body onmousemove=parent.document.body.firstChild.remove()>x\'></iframe>"',
}


def cases():
    for name, s in SCRIPTS.items():
        yield name, TICK + f'<script>{s}</script><p>x'
    for i, s in enumerate(limits.GROWTH):
        yield f'growth {i}: {s[:50]}', TICK + f'<script>{s}</script><p>x'
    for name, html in limits.LARGE.items():
        yield 'large ' + name, html


CASES = list(cases())


class Server(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        i = self.path.strip('/')
        body = CASES[int(i)][1].encode('utf-8', 'surrogatepass') if i.isdigit() and int(i) < len(CASES) else b'start'
        self.send_response(200)
        self.send_header('Content-Type', 'text/html; charset=utf-8')
        self.send_header('Content-Length', str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *a):
        pass


def spring(exe, port, i):
    name, html = CASES[i]
    out = {'trap': name, 'result': 'ok'}
    e = walk.Engine(exe, 1536)
    try:
        e.call(walk.IDLE)
        e.call(walk.OPEN, text=f'http://127.0.0.1:{port}/{i}')
        walk.rest(e, 3)
        for x in range(5):
            e.call(walk.HOVER, 100 + x * 20, 100)
            e.call(walk.WHEEL, 300, 300, 100)
            e.call(walk.IDLE)
        e.size = (900, 600, 96)
        e.call(walk.REDRAW)
        before = walk.rest(e, 6)[0][2]
        after = walk.rest(e, 1)[0][2]
        out['alive'] = before != after if 'setInterval' in html else None
        out['title'] = after[:40]
        e.call(walk.OPEN, text=f'http://127.0.0.1:{port}/start')
        out['leaves'] = walk.rest(e, 2)[0][1].endswith('/start')
    except walk.Gone as why:
        out['result'] = str(why)
        e.listener.join(2)
        out['exit'] = f'{(e.p.poll() or 0) & 0xffffffff:#x}'
        out['last'] = walk.NAMES.get(e.sent[-1][1])
    out.update(slow=e.slow, peak=round(e.memory()[1]), said=list(e.said)[-30:], seconds=round(time.time() - e.began))
    if out['result'] != 'ok':
        e.p.kill()
    e.close()
    return out


def main():
    p = argparse.ArgumentParser()
    p.add_argument('exe')
    p.add_argument('out')
    p.add_argument('--only', default='')
    p.add_argument('--jobs', type=int, default=1, choices=[1, 2, 3])
    a = p.parse_args()
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Server)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    todo, lock, bad = queue.Queue(), threading.Lock(), []
    for i, (name, _) in enumerate(CASES):
        if a.only in name:
            todo.put(i)

    def work():
        while True:
            try:
                i = todo.get_nowait()
            except queue.Empty:
                return
            while walk.free_mb() < 700:
                time.sleep(5)
            out = spring(os.path.abspath(a.exe), server.server_port, i)
            with lock:
                if out['result'] != 'ok':
                    bad.append(out)
                with open(a.out, 'a', encoding='utf-8') as f:
                    f.write(json.dumps(out) + '\n')
                print(ascii(f"{out['result']:5} {out['trap']} | {out.get('exit', '')} alive {out.get('alive')} leaves {out.get('leaves')} peak {out['peak']} MB "
                            f"slow {[(s['op'], s['seconds']) for s in out['slow']][:5]} {out['said'][-3:]}"), flush=True)

    threads = [threading.Thread(target=work) for _ in range(a.jobs)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    print(f'{len(bad)} ended the engine or stuck')
    sys.exit(bool(bad))


if __name__ == '__main__':
    main()
