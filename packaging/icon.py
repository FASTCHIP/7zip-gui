"""Draw independent project icons; Pillow needed only to regenerate artwork."""
from pathlib import Path
from PIL import Image,ImageDraw
out=Path(__file__).resolve().parents[1]/'deploy'
im=Image.new('RGBA',(384,384));d=ImageDraw.Draw(im)
d.rounded_rectangle((14,14,370,370),76,'#12304D')
d.rounded_rectangle((49,57,335,327),38,'#29B6B1')
d.rounded_rectangle((49,100,335,327),38,'#168087')
d.polygon([(49,119),(335,119),(335,185),(49,185)],fill='#168087')
d.rectangle((227,57,281,327),'#103956')
for i in range(7):
    x=228+18*(i%2); y=65+22*i;d.rectangle((x,y,x+33,y+13),'#FFDA84')
d.rounded_rectangle((225,217,283,294),15,'#FFD074');d.rounded_rectangle((241,248,267,278),7,'#103956')
d.polygon([(79,125),(201,125),(201,158),(139,287),(95,287),(158,161),(79,161)],fill='white')
for size in (32,48): im.resize((size,size),Image.Resampling.LANCZOS).save(out/f'archive-{size}.png')
