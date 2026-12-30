"""Prepare private NVS images for a blank Waveshare board. Never flash hardware."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def private(path):
    if path == ROOT or ROOT in path.parents:
        raise SystemExit("Keep all provisioning files outside the repository")
    if not path.is_file() or path.stat().st_mode & 0o077 or path.stat().st_uid != os.getuid():
        raise SystemExit("Use owner-only input files (chmod 600)")
    return path.read_text()


def prepare(config, dest):
    data = json.loads(private(config))
    ssid, password, url = [data[k] for k in ('ssid','password','url')]
    secret = private(Path(data['key_file']).resolve()).strip()
    if not re.fullmatch('[a-f0-9]{64}', secret):
        raise ValueError
    if not (1 <= len(ssid.encode()) <= 32 and 8 <= len(password.encode()) <= 63):
        raise ValueError
    if any(c in ssid + password for c in '\0\r\n'):
        raise ValueError
    label = r'[a-zA-Z0-9](?:[a-zA-Z0-9-]{0,61}[a-zA-Z0-9])?'
    if len(url) >= 256 or not re.fullmatch(r'wss://(?:'+label+r'\.)+'+label+'/gadget',url):
        raise ValueError
    if dest == ROOT or ROOT in dest.parents:
        raise ValueError
    gen = Path(os.environ['IDF_PATH'])/'components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py'
    if not gen.is_file():
        raise ValueError
    os.umask(0o077)
    dest.mkdir(mode=0o700)
    with tempfile.TemporaryDirectory(dir=dest) as work:
        tmp = Path(work)
        for name,value in dict(ssid=ssid,password=password,url=url,secret=secret).items():
            (tmp/name).write_bytes(value.encode())
        for name,rows in [('nvs',"""wifi_store,namespace,,
n,data,u8,1
s0,file,string,ssid
p0,file,string,password
cur,file,string,ssid
xixi_setup,namespace,,
agent,data,u8,1"""),('bootstrap',"""hub,namespace,,
url,file,string,url
secret,file,string,secret""")]:
            (tmp/'input.csv').write_text('key,type,encoding,value\n'+rows+'\n')
            subprocess.run([sys.executable,str(gen),'generate','input.csv',name+'.bin','0x6000'],
                           cwd=tmp,capture_output=True,check=True)
            if (tmp/(name+'.bin')).stat().st_size != 0x6000:
                raise ValueError
        for name in ('nvs.bin','bootstrap.bin'):
            (tmp/name).rename(dest/name)


if __name__ == '__main__':
    if len(sys.argv) != 3:
        raise SystemExit('Usage: prepare_device.py CONFIG NEW_PRIVATE_DIRECTORY')
    try:
        prepare(*[Path(p).resolve() for p in sys.argv[1:]])
    except (KeyError, TypeError, AttributeError, ValueError, OSError, subprocess.SubprocessError):
        raise SystemExit('Preparation failed. Check private inputs, ESP-IDF and a new output path.') from None
    print('Created two private images for a blank board. No device written.')
