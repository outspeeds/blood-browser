#!/usr/bin/env python3
"""Write the pages that `paint.probe --bench` draws: python3 tests/paint/bench_pages.py OUT. Always the same bytes."""
import pathlib
import random
import sys

WORDS = ("browser page window history engine light paper river stone garden market winter system language picture "
         "the a of and to in is was for with that by on as it from at which or an be this are were not but one all "
         "develop release version network document standard support feature private company public research early later").split()


def text_page(r):
    """A long article: a menu, a fact box, links everywhere, lists, tables and small raised numbers."""
    def sentence():
        out = []
        for _ in range(r.randint(9, 22)):
            w = r.choice(WORDS)
            k = r.random()
            if k < .09: w = f'<a href="#">{w} {r.choice(WORDS)}</a>'
            elif k < .11: w = f'<b>{w}</b>'
            elif k < .13: w = f'<i>{w}</i>'
            elif k < .14: w = f'<code>{w}</code>'
            out.append(w)
        return ' '.join(out).capitalize() + f'.<sup><a href="#">[{r.randint(1, 300)}]</a></sup> '

    def para(): return '<p>' + ''.join(sentence() for _ in range(r.randint(3, 8))) + '</p>'
    menu = ''.join(f'<li><a href="#">{r.choice(WORDS).capitalize()} {r.choice(WORDS)}</a></li>' for _ in range(40))
    facts = ''.join(f'<tr><th>{r.choice(WORDS).capitalize()}</th><td>{r.choice(WORDS)} <a href="#">{r.choice(WORDS)}</a></td></tr>' for _ in range(18))
    body = []
    for s in range(45):
        body.append(f'<h2><span>{r.choice(WORDS).capitalize()} {r.choice(WORDS)}</span><small>[<a href="#">edit</a>]</small></h2>')
        body += [para() for _ in range(r.randint(2, 6))]
        if s % 4 == 1: body.append('<ul>' + ''.join(f'<li>{sentence()}</li>' for _ in range(8)) + '</ul>')
        if s % 5 == 2:
            rows = ''.join('<tr>' + ''.join(f'<td>{r.choice(WORDS)} {r.randint(1, 9999)}</td>' for _ in range(5)) + '</tr>' for _ in range(12))
            body.append(f'<table class=data><tr><th>Year<th>Name<th>Kind<th>Share<th>Notes</tr>{rows}</table>')
    return f'''<!DOCTYPE html><title>Long text</title><style>
body{{margin:0;background:#fff;color:#202122;font:14px/22px sans-serif}}
header{{height:50px;border-bottom:1px solid #a2a9b1;padding:0 24px;line-height:50px;font-weight:bold}}
nav{{float:left;width:180px;padding:12px 0 0 24px;font-size:13px}} nav ul{{list-style:none;margin:0;padding:0}}
main{{margin-left:220px;padding:0 24px}} a{{color:#36c;text-decoration:none}} p a{{text-decoration:underline}}
h1,h2{{font:28px/36px serif;border-bottom:1px solid #a2a9b1;margin:16px 0 8px}} h2{{font-size:22px;line-height:30px}}
h2 small{{font:13px sans-serif;margin-left:8px}} sup{{font-size:11px;line-height:1}} code{{background:#f8f9fa;border:1px solid #eaecf0;border-radius:2px;padding:1px 4px}}
.facts{{float:right;width:250px;margin:0 0 12px 20px;border:1px solid #a2a9b1;background:#f8f9fa;font-size:12px;line-height:18px}}
.data{{border-collapse:collapse}} .data td,.data th{{border:1px solid #a2a9b1;padding:3px 8px}} .data th{{background:#eaecf0}}
</style><header>Articles</header><nav><ul>{menu}</ul></nav><main><h1>Long text</h1><table class=facts>{facts}</table>{''.join(body)}</main>'''


def shadow_page(r):
    """Rounded cards with soft shadows, over a light page."""
    kinds = ['0 1px 3px rgba(0,0,0,.2),0 8px 24px rgba(20,30,60,.16)', '0 10px 40px rgba(0,0,0,.25)',
             '0 2px 4px #0003,0 0 0 1px #0001,0 16px 32px -8px #00205030', 'inset 0 2px 6px #0004,0 4px 12px #0003']
    cards = ''.join(f'<div class=card style="box-shadow:{kinds[i % 4]};border-radius:{[12, 6, 20, 0][i // 4 % 4]}px">'
                    f'<b>{r.choice(WORDS)}</b><p>{" ".join(r.choice(WORDS) for _ in range(9))}</p></div>' for i in range(160))
    return f'''<!DOCTYPE html><title>Shadows</title><style>body{{margin:0;padding:16px;background:#eef1f6;font:13px/18px sans-serif}}
.card{{display:inline-block;width:150px;height:110px;margin:12px;padding:10px;background:#fff;vertical-align:top}} p{{margin:4px 0}}</style>{cards}'''


def image_page(r):
    """Pictures made smaller, bigger and not at all, cut round, see-through, tiled, and gradients."""
    sizes = [(640, 480, 200, 150), (1600, 1200, 300, 225), (120, 80, 240, 160), (200, 150, 200, 150), (900, 900, 96, 96), (333, 217, 281, 183)]
    cells = []
    for i in range(72):
        w, h, tw, th = sizes[i % 6]
        clear = 'xclear' if i % 5 == 0 else ''
        cells.append(f'<img src="sample:{w}x{h}{clear}" style="width:{tw}px;height:{th}px;border-radius:{[0, 10, 999][i % 3]}px">')
        if i % 8 == 7: cells.append('<div class=tiles></div><div class=photo></div><div class=sky></div>')
    return f'''<!DOCTYPE html><title>Images</title><style>body{{margin:10px;background:#fafafa}} img{{margin:6px;vertical-align:top}}
.tiles{{height:60px;background:url("sample:tile")}} .photo{{height:180px;background:url("sample:photo") center/cover}}
.sky{{height:90px;background:linear-gradient(160deg,#3a6df0,#9fd0ff 60%,#fff)}}</style>{''.join(cells)}'''


def hover_page(r):
    """The article with a transition on its links and a header that stays, as most sites have."""
    return text_page(r).replace('</style>', 'a{transition:color .1s} header{position:sticky;top:0;background:#fff}</style>', 1)


out = pathlib.Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
for name, make in (('text', text_page), ('shadows', shadow_page), ('images', image_page), ('hover', hover_page)):
    (out / f'{name}.html').write_text(make(random.Random(7)), encoding='utf-8', newline='\n')
