"""ISAAC-64 stream for authorized local Moments media keys.

Algorithm: Bob Jenkins' ISAAC-64. WeChat word ordering and vendor test vectors
were checked against https://github.com/334456777/WeFlow/blob/main/crates/weflow-core/src/isaac64.rs
No process memory access or key discovery is performed here.
"""
MASK=(1<<64)-1

def mix(v):
    a,b,c,d,e,f,g,h=v
    a=(a-e)&MASK;f^=h>>9;h=(h+a)&MASK
    b=(b-f)&MASK;g=(g^(a<<9))&MASK;a=(a+b)&MASK
    c=(c-g)&MASK;h^=b>>23;b=(b+c)&MASK
    d=(d-h)&MASK;a=(a^(c<<15))&MASK;c=(c+d)&MASK
    e=(e-a)&MASK;b^=d>>14;d=(d+e)&MASK
    f=(f-b)&MASK;c=(c^(e<<20))&MASK;e=(e+f)&MASK
    g=(g-c)&MASK;d^=f>>17;f=(f+g)&MASK
    h=(h-d)&MASK;e=(e^(g<<14))&MASK;g=(g+h)&MASK
    return [a,b,c,d,e,f,g,h]

class Isaac64:
    def __init__(self,key):
        if not str(key).isdigit() or not 0<=int(key)<=MASK:raise ValueError('Invalid Moments media key')
        self.mm=[0]*256;self.rs=[int(key)]+[0]*255
        self.a=self.b=self.c=0
        v=[0x9e3779b97f4a7c13]*8
        for _ in range(4):v=mix(v)
        for source in (self.rs,self.mm):
            for i in range(0,256,8):
                v=mix([(v[j]+source[i+j])&MASK for j in range(8)])
                self.mm[i:i+8]=v
        self.count=0
    def refill(self):
        self.c=(self.c+1)&MASK;self.b=(self.b+self.c)&MASK
        for i in range(256):
            x=self.mm[i]
            if i%4==0:self.a=(self.a^(~(self.a<<21)))&MASK
            elif i%4==1:self.a^=self.a>>5
            elif i%4==2:self.a=(self.a^(self.a<<12))&MASK
            else:self.a^=self.a>>33
            self.a=(self.a+self.mm[(i+128)&255])&MASK
            y=(self.mm[(x>>3)&255]+self.a+self.b)&MASK
            self.mm[i]=y;self.b=(self.mm[(y>>11)&255]+x)&MASK;self.rs[i]=self.b
        self.count=256
    def stream(self,size):
        out=bytearray()
        while len(out)<size:
            if not self.count:self.refill()
            self.count-=1;out.extend(self.rs[self.count].to_bytes(8,'big'))
        return bytes(out[:size])

def decode_image(raw,key):
    import io
    from PIL import Image
    def valid(data):
        try:
            with Image.open(io.BytesIO(data)) as image:image.verify()
            return True
        except Exception:return False
    if valid(raw):return raw
    if not key:raise ValueError('Encrypted Moments image has no key in the cached post')
    stream=Isaac64(key).stream(len(raw))
    decoded=bytes(a^b for a,b in zip(raw,stream))
    if not valid(decoded):raise ValueError('Moments image key did not decode a valid image')
    return decoded
