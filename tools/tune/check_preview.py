from playwright.sync_api import sync_playwright
from pathlib import Path
import sys
import numpy as np
from controls import render
with sync_playwright() as pw:
    browser = pw.chromium.launch(channel="chrome", headless=True)
    page = browser.new_page()
    errors = []
    page.on("pageerror", lambda e: errors.append(str(e)))
    page.goto(Path(".cache/HEAVEN-Tune.html").resolve().as_uri())
    page.set_default_timeout(4000)
    page.wait_for_function("typeof wet !== 'undefined' && !!wet")

    assert page.is_visible("#pitch") and not page.is_visible("#accent")
    data = page.evaluate("[[...dry.slice(0,48000)],[...wet.slice(0,48000)]]")
    x,y = np.array(data,dtype="f")
    native = render(x, retune=0, key="D", scale="minor")
    error = np.max(abs(native[:-960]-y[:-960]))
    print("native difference", error)
    assert error < .001
    if "--capture" in sys.argv:
        for mode, preset in [("pitch", None), ("accent", "Push")]:
            page.click("[data-view="+mode+"]")
            if preset:
                page.click("[data-preset="+preset+"]")
            page.wait_for_timeout(250)
            page.locator("section").screenshot(path=".cache/"+mode+".png")
        page.click("#reset")
    for w in [380,1040]:
        page.set_viewport_size(dict(width=w,height=1024))
        for skin in ["Neon","Device","Grass","Spectral"]:
            page.select_option("#theme",label=skin)
            for mode in ["pitch", "accent"]:
                page.click("[data-view="+mode+"]")
                page.wait_for_timeout(80)
                issues = page.evaluate("""[...document.querySelectorAll('section,header,button,.bar,.knob,.caption,.section,.col')].filter(el=>el.scrollWidth>el.clientWidth+2).map(el=>[el.className,el.textContent.slice(0,14)])""")
                assert not issues,(w,skin,mode,issues)
    page.click("[data-preset=Push]")
    page.click("#play")
    page.wait_for_timeout(300)
    assert page.evaluate("ctx.state==='running' && cursor>0")
    page.evaluate("window.beforeSwitch = {source, wet, params: JSON.stringify(state)}")
    for view in ["pitch", "accent"]:
        page.click(f"[data-view={view}]")
        assert page.evaluate("""source === beforeSwitch.source && wet === beforeSwitch.wet &&
                                JSON.stringify(state) === beforeSwitch.params""")
    page.click("[data-preset=Smooth]")
    assert page.evaluate("state.retune===65 && state.impact===0")
    page.click("[data-preset=Hard]")
    page.wait_for_timeout(200)
    assert page.evaluate("source && state.retune===0")
    page.click("#play")
    page.click("[data-note='1']")
    assert page.evaluate("mode==='Custom' && !!(mask&2)")
    page.click("#restore")
    page.click("#xy",position={"x":175,"y":50})
    page.wait_for_timeout(200)
    assert page.evaluate("state.impact>0 && state.tail>3")
    page.click("#power")
    page.wait_for_timeout(100)
    assert page.evaluate("wet.every((x,i)=>x===dry[i])")
    page.click("#reset")
    page.click("[data-view=pitch]")
    handle = page.locator("[data-id=retune]").bounding_box()
    page.mouse.move(handle["x"]+50,handle["y"]+40)
    page.mouse.down()
    page.mouse.move(handle["x"]+50,handle["y"]+20)
    page.mouse.up()
    assert page.evaluate("state.retune>12")
    import io
    from scipy.io import wavfile
    stream = io.BytesIO()
    wavfile.write(stream,48000,x)
    blob = stream.getvalue()
    page.set_input_files("#audio",{"name":"test.wav","mimeType":"audio/wav","buffer":blob})
    page.wait_for_function("document.querySelector('#file').textContent==='test.wav'",timeout=2000)
    page.wait_for_timeout(200)
    assert page.evaluate("dry.length===48000 && wet.every(Number.isFinite)")
    assert not errors
    browser.close()
