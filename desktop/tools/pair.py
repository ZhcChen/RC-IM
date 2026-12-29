# 用法：pair.py out.png ref.png mine.png [ref 裁掉顶部像素]
import sys
from PIL import Image
out, ref, mine = sys.argv[1:4]
cut = int(sys.argv[4]) if len(sys.argv) > 4 else 60
a = Image.open(ref).convert('RGB'); a = a.crop((0, cut, a.width, a.height))
b = Image.open(mine).convert('RGB')
W = 1000
a = a.resize((W, int(a.height * W / a.width))); b = b.resize((W, int(b.height * W / b.width)))
o = Image.new('RGB', (W * 2 + 10, max(a.height, b.height)), (255, 0, 255)); o.paste(a, (0, 0)); o.paste(b, (W + 10, 0)); o.save(out)
