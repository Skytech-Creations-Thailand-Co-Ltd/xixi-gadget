import json
from pathlib import Path
import tempfile
from prepare_device import prepare

with tempfile.TemporaryDirectory() as work:
    root = Path(work)
    config, key, out = root/'config', root/'key', root/'out'
    key.write_text('a'*64)
    key.chmod(0o600)
    data = dict(ssid='demo,家',password='sample,pass',url='wss://hub.example.org/gadget',key_file=str(key))
    config.write_text(json.dumps(data))
    config.chmod(0o600)
    prepare(config,out)
    for name, fields in [('nvs',['wifi_store',data['ssid'],data['password'],'xixi_setup']),
                         ('bootstrap',['hub',data['url'],key.read_text()])]:
        f = out/(name+'.bin')
        assert not f.stat().st_mode & 0o077
        assert all(v.encode()+b'\0' in f.read_bytes() for v in fields)
    for field,val in [('url','ws://bad/gadget'),('ssid','a'*33),('password','short')]:
        config.write_text(json.dumps({**data,field:val}))
        try:
            prepare(config,root/'bad')
        except ValueError:
            continue
        raise AssertionError(field)
    print('Provisioning checks passed')
