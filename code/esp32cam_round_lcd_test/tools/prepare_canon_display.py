"""Keep the source diagrams unchanged; strengthen their faint tomoe ring."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1] / 'assets/sharingan/canon'
for name in ['Sharingan_simple', 'Sharingan_double', 'Sharingan_triple']:
    source = (ROOT / (name + '.svg')).read_text(encoding='utf-8')
    # Only these source files' connecting circles have this exact style.
    assert source.count('stroke-opacity:0.3') == 1
    display = source.replace('stroke-opacity:0.3', 'stroke-opacity:1')
    assert re.search(r'r="90"\s+id="circle"', display)
    (ROOT / (name + '_display.svg')).write_text(display, encoding='utf-8')
print('PASS: original ring radius and width retained; display opacity restored')
