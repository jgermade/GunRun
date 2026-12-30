// SPDX-License-Identifier: GPL-3.0-only
namespace ms3edge {
static int delta(uint32_t a,uint32_t b) {
    if(!a||!b)return a==b?0:640;
    return std::abs(int(a&255)-int(b&255))+std::abs(int(a>>8&255)-int(b>>8&255))+std::abs(int(a>>16&255)-int(b>>16&255));
}
void Ring::step(){
    int next=0,n=0;
    for(int i=0;i<512;i++)if(votes[i]){
        int count=0;
        for(unsigned v=votes[i];v;v&=v-1)count++;
        if(count>n){n=count;next=i;}
    }
    int left=320,right=0;
    for(int bit=0;bit<32;bit++)if((votes[next]>>bit)&1){
        int x=((next+16*bit+128)&511)-128;
        if(x>=-24&&x<336){left=std::min(left,x);right=std::max(right,x+15);}
    }
    live=n>=18&&left<=8&&right>=311;
    if(!live){phase=-1;saved=ahead=0;return;}
    left=8;right=311; // preserve every strip as it crosses the 304px aperture
    const int dx=((next-phase+256)&511)-256;
    const bool keep=phase>=0&&std::abs(dx)<=12;
    world=keep?world-dx:((512-next)&511);
    int from=keep?std::clamp(lo-saved+dx,-B,left):left;
    int to=keep?std::clamp(hi+ahead+dx,right,319+B):right;
    for(int y=0;y<H;y++){
        auto *row=color[y]+B;
        for(int x=from;x<left;x++)row[x]=tail[y][x-dx+B];
        for(int x=right+1;x<=to;x++)row[x]=head[y][x-dx-288];
        std::copy_n(row-B,B+32,tail[y]);
        std::copy_n(row+288,B+32,head[y]);
    }
    saved=left-from;ahead=to-right;
    phase=next;lo=left;hi=right;
}
void Streams::finish(){
    ring[0].step();ring[1].step();
    active=ring[0].live&&ring[1].live;
    if(active)publish(*this);
}
// Select contiguous donor runs, with displacement constant for a group of rows.
// Keep dither phase and transparent ink on each independently scrolling plane.
static void widen(Ring& r,int dir,int pad) {
    int x=dir>0?r.hi+r.ahead:r.lo-r.saved;
    int need=dir>0?319+pad-x:pad+x;
    if(need<=0)return;
    for(int y=0;y<H;y+=8){
        int bestCost=100000000,shift=16,dy=0;
        for(int dx=12;dx<=72;dx+=4)for(int off=-12;off<=12;off+=2){
            if(y+off<0||y+7+off>=H)continue;
            int cost=dx*6+std::abs(off)*45;
            for(int j=0;j<8&&cost<bestCost;j++){
                auto* t=r.color[y+j]+B+x;
                auto* s=r.color[y+j+off]+B+x-dx*dir;
                cost+=delta(*t,*s)*4+delta(t[-dir],s[-dir])*3+delta(t[-2*dir],s[-2*dir])+delta(t[-4*dir],s[-4*dir]);
            }
            if(cost<bestCost){shift=dx;dy=off;bestCost=cost;}
        }
        for(int j=0;j<8;j++){
            auto *t=r.color[y+j]+B+x;
            auto *s=r.color[y+j+dy]+B+x;
            for(int d=1;d<=need;d++)t[dir*d]=s[((d-1)%shift+1-shift)*dir];
        }
    }
}
void compose(const uint32_t *in,std::vector<uint32_t>& out){
    const int w=width(),pad=(w-320)/2;
    out.resize(w*H);
    std::vector<uint16_t> source;
    if (edge.soft.Ready(w)) source.assign(out.size(), neogecomp::SoftWideImage::kHardware);
    const bool fill=extended()&&streams.active;
    if(fill)for(int i=0;i<2;i++){
        auto& r=streams.ring[i];
        widen(r,-1,pad);
        int extra=right(r,i,pad);
        r.ahead+=extra;
        widen(r,1,pad);
        r.ahead-=extra;
    }
    for(int y=0;y<H;y++){
        auto *row=out.data()+w*y;
        for(int x=-pad;x<320+pad;x++){
            if(x>=8&&x<312){row[x+pad]=in[320*y+x];continue;}
            auto p=edge.rgb[y][x&511];
            if(fill&&!streams.overlay[y][B+x]){
                auto q=streams.ring[1].color[y][B+x];
                if(!q)q=streams.ring[0].color[y][B+x];
                if(q) {
                    p=q;
                    if (!source.empty()) source[y*w+x+pad] = 2;
                }
            }
            row[x+pad]=p;
        }
    }
    edge.soft.Apply(out, source, w);
}
}
