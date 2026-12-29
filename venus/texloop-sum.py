import re,sys
from collections import OrderedDict
d=OrderedDict();cfg=None
for l in open(sys.argv[1]):
    if l.startswith('CFG'): cfg=l.strip()[4:]; d.setdefault(cfg,[]).append(None)
    m=re.search(r'bad (\d+) \| levels \d+ stuck (\d+) readback-only (\d+)',l)
    if m and cfg: d[cfg][-1]=tuple(map(int,m.groups()))
for c,v in d.items():
    ok=[a for a in v if a]
    print(f"{c:62} launches {len(v):3} no-result {len(v)-len(ok)} with-errors {sum(1 for a in ok if a[1] or a[2]):3}  bad levels {sum(a[1] for a in ok):5} bad reads {sum(a[2] for a in ok):4}")
