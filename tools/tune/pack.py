from base64 import b64encode
from pathlib import Path
src = Path("tools/tune/preview.html").read_text(encoding="utf-8")
for token, file in [("WASM_DATA", ".cache/tune.wasm"), ("FONT_DATA", "source/assets/OxaniumSemiBold.ttf"),
                    ("PIXEL_DATA", "source/assets/PixelifySans.ttf")]:
    src = src.replace(token, b64encode(Path(file).read_bytes()).decode())
for font in ("Oxanium", "PixelifySans"):
    src += "\n<!-- " + Path("ThirdParty/"+font+"-OFL.txt").read_text(encoding="utf-8") + " -->"
Path(".cache/HEAVEN-Tune.html").write_text(src, encoding="utf-8")
