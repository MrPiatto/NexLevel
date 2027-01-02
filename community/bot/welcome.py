"""The picture for who joins the Discord server: their profile picture becomes the cube of a level.

Only the picture and the member number are drawn: names can have any letter or emoji, so Discord writes them.
"""
import io
import os

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
CUBE, AT = 156, (882, 124)  # the cube stands on the blocks of welcome.png
TEAL, INK, WHITE = (47, 230, 207), (19, 10, 48), (255, 255, 255)
BIG = 4  # drawn bigger and made small: smooth edges


def card(avatar: bytes | None, number: int) -> bytes:
    im = Image.open(os.path.join(HERE, "welcome.png")).convert("RGB")
    x, y = AT
    try:
        with Image.open(io.BytesIO(avatar or b"")) as a:
            if a.width * a.height > 4_000_000:
                raise ValueError("too big")
            a = a.convert("RGBA").resize((CUBE, CUBE), Image.LANCZOS)
        face = Image.new("RGBA", a.size, INK)
        face.alpha_composite(a)
    except (OSError, ValueError, Image.DecompressionBombError):  # no picture: an empty cube
        face = Image.new("RGBA", (CUBE, CUBE), TEAL)
    im.paste(WHITE, (x - 5, y - 5, x + CUBE + 5, y + CUBE))
    im.paste(face.convert("RGB"), (x, y))

    # the pointer and the name tag, like the ones of the players in a room
    font = ImageFont.truetype(os.path.join(HERE, "welcome.ttf"), 30 * BIG)
    text = f"Member #{number}"
    w = font.getlength(text) / BIG
    tag = Image.new("RGBA", (im.width * BIG, 130 * BIG), (0, 0, 0, 0))
    d = ImageDraw.Draw(tag)
    left = min(x + CUBE - 6, im.width - w - 48)
    s = lambda *pts: [(px * BIG, py * BIG) for px, py in pts]
    d.polygon(s((left - 26, 78), (left + 12, 92), (left - 6, 98), (left - 12, 116)), fill=TEAL, outline=INK, width=2 * BIG)
    d.polygon(s((left + 10, 28), (left + w + 34, 28), (left + w + 34, 66), (left + w + 24, 76), (left, 76), (left, 38)), fill=TEAL)
    d.text(((left + 17) * BIG, 52 * BIG), text, font=font, fill=INK, anchor="lm")
    tag = tag.resize((im.width, 130), Image.LANCZOS)
    im.paste(tag, (0, 24), tag)
    out = io.BytesIO()
    im.save(out, "PNG", optimize=True)
    return out.getvalue()
