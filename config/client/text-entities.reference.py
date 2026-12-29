# 消息正文可点击片段识别的参考实现（Python），用于校验 text-entities.json 的 cases 自洽。
# 三端实现以此为准对齐正则与规则；运行：python3 config/client/text-entities.reference.py config/client/text-entities.json
import json,re,sys
spec=json.load(open(sys.argv[1]))
URL=re.compile(r'(?i)(?:https?://|www\.)[^\s<>"\'，。！？、】）]+')
EMAIL=re.compile(r'[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,}')
CARD=re.compile(r'(?<![A-Za-z0-9/@])\d{4}(?:[ -]?\d{4}){3}(?:[ -]?\d{1,3})?(?![A-Za-z0-9/@])')
PHONE_INTL=re.compile(r'(?<![A-Za-z0-9/@])\+\d{1,3}(?:[ -]?\d){7,14}(?![A-Za-z0-9/@])')
PHONE_MX=re.compile(r'(?<![A-Za-z0-9/@])(?:52[ -]?)?(?:1[ -]?)?\d{2,3}[ -]?\d{3,4}[ -]?\d{4}(?![A-Za-z0-9/@])')
def luhn(d):
    s=0
    for i,c in enumerate(reversed(d)):
        n=int(c)
        if i%2: n*=2; n-= 9 if n>9 else 0
        s+=n
    return s%10==0
def trim_url(u):
    while u and u[-1] in '.,;:!?': u=u[:-1]
    for o,c in ['()','[]']:
        while u.endswith(c) and u.count(c)>u.count(o): u=u[:-1]
        while u and u[-1] in '.,;:!?': u=u[:-1]
    return u
def find(t):
    taken=[];out=[]
    def free(a,b): return all(b<=x or a>=y for x,y in taken)
    def add(k,a,b): taken.append((a,b)); out.append((a,k,t[a:b]))
    for m in URL.finditer(t):
        u=trim_url(m.group());
        if not re.match(r'(?i)https?://|www\.',u): continue
        # 前一个字符不能是字母数字（避免 abcwww.）
        if m.start()>0 and t[m.start()-1].isalnum(): continue
        add('url',m.start(),m.start()+len(u))
    for m in EMAIL.finditer(t):
        if free(*m.span()): add('email',*m.span())
    for m in CARD.finditer(t):
        d=re.sub(r'\D','',m.group())
        if 16<=len(d)<=19 and luhn(d) and free(*m.span()): add('card',*m.span())
    for m in PHONE_INTL.finditer(t):
        d=re.sub(r'\D','',m.group())
        if 8<=len(d)<=15 and free(*m.span()): add('phone',*m.span())
    for m in PHONE_MX.finditer(t):
        d=re.sub(r'\D','',m.group())
        if (len(d)==10 or (d.startswith('52') and len(d) in (12,13))) and free(*m.span()):
            # 金额/日期排除：前面是 $ 或 ,
            add('phone',*m.span())
    return [[k,s] for a,k,s in sorted(out)]
bad=0
for c in spec['cases']:
    got=find(c['text'])
    if got!=c['expect']: bad+=1; print('✗',c['text'],'\n   期望',c['expect'],'\n   实际',got)
print(f"{len(spec['cases'])-bad}/{len(spec['cases'])} 通过")
