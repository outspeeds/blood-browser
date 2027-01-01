// Small, plain JavaScript jobs. Each runs five times in a page that is new, and the page sends the time of every run.
// None is written for the strengths or weaknesses of an engine: they are what pages do all day, plus two number loops.
var sink = 0
function random(seed) { return function (n) { seed = (seed * 1103515245 + 12345) % 2147483648; return seed % n } }
var jobs = {
  numbers: function () {
    var inside = 0
    for (var y = 0; y < 240; y++) for (var x = 0; x < 320; x++) {
      var a = 0, b = 0, i = 0, p = x / 160 - 1.5, q = y / 120 - 1
      while (a * a + b * b < 4 && i < 100) { var t = a * a - b * b + p; b = 2 * a * b + q; a = t; i++ }
      if (i === 100) inside++
    }
    return inside
  },
  bytes: function () {
    var a = new Uint8Array(200000), s = 0
    for (var r = 0; r < 16; r++) for (var i = 0; i < a.length; i++) { a[i] = a[i] + i * 7; s = (s + a[i]) | 0 }
    return s
  },
  objects: function () {
    function Point(x, y) { this.x = x; this.y = y }
    Point.prototype.plus = function (o) { return new Point(this.x + o.x, this.y + o.y) }
    var p = new Point(0, 0), d = new Point(1, 2)
    for (var i = 0; i < 100000; i++) p = p.plus(d)
    return p.x + p.y
  },
  closures: function () {
    var a = []; for (var i = 0; i < 200000; i++) a.push(i)
    return a.map(function (x) { return x * 3 }).filter(function (x) { return x % 2 === 0 }).reduce(function (s, x) { return s + x }, 0) + a.slice().reverse().indexOf(5)
  },
  sorting: function () {
    var n = random(5), a = []; for (var i = 0; i < 10000; i++) a.push({ k: n(1000000) })
    a.sort(function (x, y) { return x.k - y.k }); return a[5000].k
  },
  maps: function () {
    var m = new Map(), o = {}, s = 0
    for (var i = 0; i < 20000; i++) { m.set('k' + i % 5000, i); o['k' + i % 3000] = i }
    m.forEach(function (v) { s += v }); for (var k in o) s += o[k]; return s
  },
  strings: function () {
    var n = random(9), s = ''
    for (var i = 0; i < 100000; i++) s += String.fromCharCode(97 + n(26)) + (i % 9 ? '' : ' ')
    return s.split(' ').map(function (w) { return w.toUpperCase() + w.slice(1, 3) }).join('-').length + s.indexOf('zzzz')
  },
  patterns: function () {
    var s = ''; for (var i = 0; i < 20000; i++) s += 'user' + i + '@mail' + i % 7 + '.example, '
    return s.match(/[a-z]+\d+@[a-z0-9]+\.example/g).length + s.replace(/(\d+)@/g, '<$1>').length
  },
  json: function () {
    var a = []; for (var i = 0; i < 3000; i++) a.push({ id: i, name: 'item ' + i, tags: ['a', 'b'], in: { x: i / 3, ok: true } })
    return JSON.stringify(JSON.parse(JSON.stringify(a))).length
  },
  elements: function () {
    var all = document.createElement('div'); document.body.appendChild(all)
    for (var i = 0; i < 1000; i++) { var e = document.createElement('p'); e.className = 'c' + i % 10; e.textContent = 'line ' + i; all.appendChild(e) }
    all.querySelectorAll('.c3').forEach(function (e) { e.style.color = 'red'; e.setAttribute('data-x', '1') })
    var h = all.offsetHeight; all.remove(); return h
  }
}
var names = Object.keys(jobs), times = {}, turn = 0
function step() {
  var name = names[turn % names.length], t = performance.now()
  sink += jobs[name]()
  ;(times[name] = times[name] || []).push(performance.now() - t)
  if (++turn < names.length * 5) setTimeout(step, 0); else mark('js', times)
}
addEventListener('load', function () { setTimeout(step, 50) })
