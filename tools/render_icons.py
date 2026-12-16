import sys; sys.path.insert(0,'/home/claude/vista2')
import icons as I
from playwright.sync_api import sync_playwright
DINO=open('/home/claude/vista/dino.svg').read()
out='/home/claude/tools/assets/'
with sync_playwright() as p:
    b=p.chromium.launch(); pg=b.new_page(viewport={'width':64,'height':64},device_scale_factor=1)
    for n,f in I.ALL:
        for s in (48,16):
            html='<html><body style="margin:0;background:transparent">%s%s</body></html>'%(I.DEFS,f(s))
            pg.set_content(html)
            pg.locator('svg').last.screenshot(path=out+'%s_%d.png'%(n,s),omit_background=True)
    b.close()
print('ok')
