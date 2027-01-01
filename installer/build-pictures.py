# Copyright (C) 2026-2027 Big M Lab. SPDX-License-Identifier: GPL-3.0-only
"""Makes the pictures of the setup in installer/pictures/ from installer/logo-mark.png (the logo without its
blue square): corner-*.png for the upper right corner of every page, side-*.png for the left of the last page.

The setup fills the whole area with the picture, so the space around the logo has to be in it. There is one
file for each display scaling of Windows (100% to 250%); the setup takes the one that fits. Run it again
when the logo changes:  python installer/build-pictures.py   (needs Pillow)
"""
import os
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "pictures")
# from the documentation of WizardSmallImageFile and WizardImageFile
CORNER = (58, 77, 97, 116, 124, 143, 159)
SIDE = ((202, 386), (269, 515), (336, 643), (403, 772), (430, 824), (498, 953), (534, 1022))

logo = Image.open(os.path.join(HERE, "logo-mark.png")).convert("RGBA")
logo = logo.crop(logo.getchannel("A").getbbox())


def picture(name, size, width, right):
    """the logo, width pixels wide, in the middle of the height and right pixels from the right"""
    height = round(width * logo.height / logo.width)
    p = Image.new("RGBA", size, (255, 255, 255, 0))
    p.paste(logo.resize((width, height), Image.LANCZOS), (size[0] - right - width, (size[1] - height) // 2))
    p.save(os.path.join(OUT, name), optimize=True)


os.makedirs(OUT, exist_ok=True)
for s in CORNER:
    picture("corner-%03d.png" % s, (s, s), round(s * 44 / 58), round(s * 11 / 58))     # in line with the buttons
for w, h in SIDE:
    picture("side-%03d.png" % w, (w, h), round(w * 0.64), round(w * 0.18))
