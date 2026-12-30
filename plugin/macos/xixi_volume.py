"""Recognize only explicit whole-utterance gadget speaker commands."""
import re
import unicodedata


def volume_request(text):
    phrase = unicodedata.normalize("NFKC", text).lower().strip(" 。.!！,，")
    phrase = re.sub(r"\s+", "", phrase)
    if phrase in {"louder", "volumeup", "turnupthevolume"}:
        return 101
    if phrase in {"quieter", "volumedown", "turndownthevolume"}:
        return 102
    phrase = re.sub(r"^(?:請|请|麻煩|麻烦)?(?:幫我|帮我)?(?:將|把)?(?:個|个)?(?:gadget|小機|小机)?", "", phrase)
    move = re.fullmatch(r"(?:音量|聲音|声音)?(?:調|调|開|开)?(大|細|细|小)(?:聲|声)?(?:啲|啲啲|啲啦|一啲|一點|一点|點|点|一些|啲呀|啲啊|D|d)", phrase)
    if move:
        return 101 if move[1] == "大" else 102
    level = re.fullmatch(r"(?:音量|聲音|声音|volume)(?:調到|调到|調至|调至|設為|设为|調成|调成|到|開到|开到|to)?(?:百分之)?([0-9]{1,3}|一百|[一二三四五六七八九]?十[一二三四五六七八九]?|[零一二三四五六七八九])%?", phrase)
    if not level:
        return None
    raw = level[1]
    digits = "零一二三四五六七八九"
    if raw.isascii():
        value = int(raw)
    elif raw == "一百":
        value = 100
    elif "十" in raw:
        tens, ones = raw.split("十")
        value = 10 * digits.index(tens or "一") + digits.index(ones or "零")
    else:
        value = digits.index(raw)
    return value if value <= 100 else None
