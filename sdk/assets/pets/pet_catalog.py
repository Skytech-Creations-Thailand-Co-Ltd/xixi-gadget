import os
import json
import re

MAX_PETS = 10
ID_LEN, NAME_LEN = 24, 16
ID_FIELD, NAME_FIELD = 25, 17          # null-terminated row fields
_SLUG = re.compile(r"^[a-z0-9]+(?:-[a-z0-9]+)*$")
_NAME = re.compile(r"^[\x20-\x7e]{1,%d}$" % NAME_LEN)
_EXTS = (".webp", ".png")


def _fail(msg):
    raise SystemExit("pets.json: " + msg)


def load_catalog(source_dir):
    """Optional source_dir/pets.json -> [(id, name, filename)] or None."""
    path = os.path.join(source_dir, "pets.json")
    if not os.path.isfile(path):
        return None
    try:
        with open(path, "rb") as handle:
            data = json.loads(handle.read().decode("utf-8"))
    except (OSError, UnicodeDecodeError, ValueError) as exc:
        return _fail("unreadable (%s)" % exc)
    if not isinstance(data, list) or not 1 <= len(data) <= MAX_PETS:
        return _fail("expected 1..%d entries" % MAX_PETS)

    items, seen = [], set()
    for entry in data:
        if not isinstance(entry, dict):
            return _fail("entry is not an object")
        pid, pname, pfile = entry.get("id"), entry.get("name"), entry.get("file")
        if not isinstance(pid, str) or len(pid) > ID_LEN or not _SLUG.fullmatch(pid):
            return _fail("bad id %r" % (pid,))
        if pid == "uploaded" or pid in seen:
            return _fail("duplicate id %r" % (pid,))
        seen.add(pid)
        if not isinstance(pname, str) or not pname.strip() or not _NAME.fullmatch(pname):
            return _fail("bad name %r" % (pname,))
        if (not isinstance(pfile, str) or not pfile or pfile.startswith(".")
                or "/" in pfile or "\\" in pfile or pfile != os.path.basename(pfile)
                or not pfile.lower().endswith(_EXTS)):
            return _fail("bad file %r" % (pfile,))
        if os.path.islink(os.path.join(source_dir, pfile)) or not os.path.isfile(os.path.join(source_dir, pfile)):
            return _fail("missing sheet %s" % pfile)
        items.append((pid, pname, pfile))
    # sheet dimensions (1536x2288) are validated later, at pack time
    return items


def encode_catalog(items):
    """[(id, name, filename)] -> binary rows: id[25] + name[17], null padded."""
    rows = bytearray()
    for pid, pname, _pfile in items:
        rows += pid.encode("ascii")[:ID_FIELD - 1].ljust(ID_FIELD, b"\x00")
        rows += pname.encode("ascii")[:NAME_FIELD - 1].ljust(NAME_FIELD, b"\x00")
    return bytes(rows)
