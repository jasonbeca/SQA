#pragma once
#include "angular_tables.h"
#include "iip_tables.h"
#include "sample_plane.h"
#include "intra_analysis.h"
#include <algorithm>
#include <span>
namespace sqa {
inline std::vector<unsigned> improvedAngularIntraPrediction(const SamplePlane& plane,unsigned x0,unsigned y0,unsigned w,unsigned h,unsigned mode,bool mipf,IntraPredictionTrace* trace=nullptr) {
    if(w<4 || h<4 || w>64 || h>64 || (w&(w-1)) || (h&(h-1)) || x0>=plane.width() || y0>=plane.height() || w>plane.width()-x0 || h>plane.height()-y0 || mode>=66 || mode==33)throw std::invalid_argument("Unsupported improved angular prediction inputs");
    const unsigned midpoint=1u<<(plane.bitDepth()-1),maximum=(1u<<plane.bitDepth())-1;
    std::vector<unsigned> r(2*w+1,midpoint),c(2*h+1,midpoint);bool top=false,left=false;
    auto fill=[&](std::vector<unsigned>& refs,unsigned n,bool horizontal,bool& available){
        for(unsigned i=1;i<=2*n;++i){auto v=plane.sample(horizontal?int(x0+i-1):int(x0)-1,horizontal?int(y0)-1:int(y0+i-1));
            if(i<=n){if(v){refs[i]=*v;available=true;}}
            else refs[i]=(v && available)?*v:refs[i-1];
        }
    };
    fill(r,w,true,top);fill(c,h,false,left);
    const auto corner=plane.sample(int(x0)-1,int(y0)-1);r[0]=c[0]=corner?*corner:top?r[1]:left?c[1]:midpoint;
    captureIntraReferences(trace,plane,x0,y0,w,h,mode,mipf,false,true,false,r,c);
    auto reference=[&](bool horizontal,int position)->unsigned {
        const auto& primary=horizontal?r:c;const auto& crossed=horizontal?c:r;
        if(position>=-1)return primary[std::min<std::size_t>(std::size_t(position+1),primary.size()-1)];
        return crossed[std::min<std::size_t>(std::size_t(-position-1),crossed.size()-1)];
    };
    std::vector<std::int64_t> original(w*h);
    if(mode==24) { // Horizontal
        for(unsigned y=0;y<h;++y){
            const std::int64_t le_m2 = y>=2 ? c[y-1] : (y==1 ? c[0] : r[1]);
            const std::int64_t le_m1 = y>=1 ? c[y] : c[0];
            const std::int64_t le_0  = c[y+1];
            const std::int64_t le_p1 = c[y+2];
            const std::int64_t le_p2 = c[y+3];
            const std::int64_t val = (le_0 * 88 + (le_m1 + le_p1) * 63 + (le_m2 + le_p2) * 21) >> 8;
            for(unsigned x=0;x<w;++x) original[y*w+x] = val;
        }
    } else if(mode==12) { // Vertical
        for(unsigned x=0;x<w;++x){
            const std::int64_t up_m2 = x>=2 ? r[x-1] : (x==1 ? r[0] : c[1]);
            const std::int64_t up_m1 = x>=1 ? r[x] : r[0];
            const std::int64_t up_0  = r[x+1];
            const std::int64_t up_p1 = r[x+2];
            const std::int64_t up_p2 = r[x+3];
            const std::int64_t val = (up_0 * 88 + (up_m1 + up_p1) * 63 + (up_m2 + up_p2) * 21) >> 8;
            for(unsigned y=0;y<h;++y) original[y*w+x] = val;
        }
    } else if(mode==1) { // Planar
        const unsigned w2=w>>1,h2=h>>1;
        constexpr int ib_mult[5]={13,17,5,11,23};
        constexpr int ib_shift[5]={7,10,11,15,19};
        auto log2=[](unsigned n){unsigned v=0;while(n>1){n>>=1;++v;}return v;};
        const int idx_w=log2(w)-2;
        const int idx_h=log2(h)-2;
        const int im_h=ib_mult[idx_w],is_h=ib_shift[idx_w];
        const int im_v=ib_mult[idx_h],is_v=ib_shift[idx_h];
        int coef_h=0;
        for(unsigned x=1;x<=w2;++x){
            const int val_pos=r[w2+x];
            const int val_neg=r[w2-x];
            coef_h+=int(x)*(val_pos-val_neg);
        }
        int coef_v=0;
        for(unsigned y=1;y<=h2;++y){
            const int val_pos=c[h2+y];
            const int val_neg=c[h2-y];
            coef_v+=int(y)*(val_pos-val_neg);
        }
        const std::int64_t a=(std::int64_t(c[h])+r[w])<<4;
        const std::int64_t b=((std::int64_t(coef_h)<<5)*im_h+(1<<(is_h-1)))>>is_h;
        const std::int64_t cv=((std::int64_t(coef_v)<<5)*im_v+(1<<(is_v-1)))>>is_v;
        const std::int64_t base=a-(h2-1)*cv-(w2-1)*b+16;
        std::int64_t temp=base;
        for(unsigned y=0;y<h;++y){
            std::int64_t temp2=temp;
            for(unsigned x=0;x<w;++x){
                original[y*w+x]=temp2>>5;
                temp2+=b;
            }
            temp+=cv;
        }
        constexpr int filter1[4]={18,38,18,182};
        constexpr int filter2[2]={13,243};
        constexpr int filter3[3]={13,13,230};
        constexpr int filter4[4]={38,18,38,162};
        constexpr int fshift=8;
        std::int64_t basef13=base*filter1[3],basef21=base*filter2[1];
        const std::int64_t bf13=b*filter1[3],bf21=b*filter2[1],cf13=cv*filter1[3],cf21=cv*filter2[1];
        for(unsigned i=1;i<w;++i){
            basef13+=bf13;basef21+=bf21;
            original[i]=(r[i]*filter1[0]+r[i+1]*filter1[1]+r[i+2]*filter1[2]+((basef13+87*cv)>>5)+(1<<(fshift-1)))>>fshift;
            original[w+i]=(r[i+1]*filter2[0]+((basef21+269*cv)>>5)+(1<<(fshift-1)))>>fshift;
        }
        basef13=base*filter1[3];basef21=base*filter2[1];
        for(unsigned i=1;i<h;++i){
            basef13+=cf13;basef21+=cf21;
            original[w*i]=(c[i]*filter1[0]+c[i+1]*filter1[1]+c[i+2]*filter1[2]+((basef13+87*b)>>5)+(1<<(fshift-1)))>>fshift;
            original[w*i+1]=(c[i+1]*filter2[0]+((basef21+269*b)>>5)+(1<<(fshift-1)))>>fshift;
        }
        original[0]=(r[1]*filter4[0]+r[0]*filter4[1]+c[1]*filter4[2]+(r[2]+c[2])*18+((-36*base+base*filter4[3]+69*b+69*cv)>>5)+(1<<(fshift-1)))>>fshift;
        original[1]=(r[1]*filter1[0]+r[2]*filter1[1]+r[3]*filter1[2]+c[1]*13+((-base*13+base*filter1[3]+195*b+87*cv)>>5)+(1<<(fshift-1)))>>fshift;
        original[w]=(c[1]*filter1[0]+c[2]*filter1[1]+c[3]*filter1[2]+r[1]*13+((-base*13+base*filter1[3]+195*cv+87*b)>>5)+(1<<(fshift-1)))>>fshift;
        original[w+1]=((r[2]+c[2])*filter3[0]+((base*filter3[2]+(b+cv)*256)>>5)+(1<<(fshift-1)))>>fshift;
    } else if(mode==2) { // Bilinear
        auto log2=[](unsigned n){unsigned v=0;while(n>1){n>>=1;++v;}return v;};
        const int ishift_x = log2(w);
        const int ishift_y = log2(h);
        const int ishift = std::min(ishift_x, ishift_y);
        const int ishift_xy = ishift_x + ishift_y + 1;
        const int a = r[w];
        const int b = c[h];
        constexpr int tbl_wc[6] = {-1, 21, 13, 7, 4, 2};
        const int wc_diff = ishift_x > ishift_y ? ishift_x - ishift_y : ishift_y - ishift_x;
        const int wc = tbl_wc[wc_diff];
        const int c_val = (w == h) ? (a + b + 1) >> 1 : (((a << ishift_x) + (b << ishift_y)) * wc + (1 << (ishift + 5))) >> (ishift + 6);
        const int wt = (c_val << 1) - a - b;

        std::vector<int> ref_up(w), up(w);
        for(unsigned x = 0; x < w; ++x) {
            ref_up[x] = r[x+1];
            up[x] = b - ref_up[x];
            ref_up[x] <<= ishift_y;
        }
        std::vector<int> ref_le(h), le(h), wy(h + 2);
        int tmp = 0;
        for(unsigned y = 0; y < h; ++y) {
            ref_le[y] = c[y+1];
            le[y] = a - ref_le[y];
            ref_le[y] <<= ishift_x;
            wy[y] = tmp;
            tmp += wt;
        }

        wy[h] = wy[h - 1] + wt;
        wy[h + 1] = wy[h] + wt;

        const int up_m1 = r[0];
        const int le_m1 = c[0];
        const int up_m2 = left ? c[1] : midpoint;
        const int le_m2 = top ? r[1] : midpoint;

        std::vector<int> up_p(w + 4), ref_up_p(w + 4);
        up_p[0] = b - up_m2;
        up_p[1] = b - up_m1;
        ref_up_p[0] = up_m2 << ishift_y;
        ref_up_p[1] = up_m1 << ishift_y;
        for(unsigned x = 0; x < w; ++x) {
            up_p[x + 2] = up[x];
            ref_up_p[x + 2] = ref_up[x];
        }
        up_p[w + 2] = b - r[w + 1];
        up_p[w + 3] = b - r[w + 2];
        ref_up_p[w + 2] = r[w + 1] << ishift_y;
        ref_up_p[w + 3] = r[w + 2] << ishift_y;

        constexpr int filter[5] = { 82, 252, 356, 252, 82 };
        for(unsigned x = 0; x < w; ++x) {
            up[x] = (up_p[x] + up_p[x + 4]) * filter[0] + (up_p[x + 1] + up_p[x + 3]) * filter[1] + up_p[x + 2] * filter[2];
            ref_up[x] = (ref_up_p[x] + ref_up_p[x + 4]) * filter[0] + (ref_up_p[x + 1] + ref_up_p[x + 3]) * filter[1] + ref_up_p[x + 2] * filter[2];
        }

        std::vector<int> le_p(h + 4), ref_le_p(h + 4);
        le_p[0] = a - le_m2;
        le_p[1] = a - le_m1;
        ref_le_p[0] = le_m2 << ishift_x;
        ref_le_p[1] = le_m1 << ishift_x;
        for(unsigned y = 0; y < h; ++y) {
            le_p[y + 2] = le[y];
            ref_le_p[y + 2] = ref_le[y];
        }
        le_p[h + 2] = a - c[h + 1];
        le_p[h + 3] = a - c[h + 2];
        ref_le_p[h + 2] = c[h + 1] << ishift_x;
        ref_le_p[h + 3] = c[h + 2] << ishift_x;

        for(unsigned y = 0; y < h; ++y) {
            le[y] = (le_p[y] + le_p[y + 4]) * filter[0] + (le_p[y + 1] + le_p[y + 3]) * filter[1] + le_p[y + 2] * filter[2];
            ref_le[y] = (ref_le_p[y] + ref_le_p[y + 4]) * filter[0] + (ref_le_p[y + 1] + ref_le_p[y + 3]) * filter[1] + ref_le_p[y + 2] * filter[2];
        }

        constexpr int fshift = 10;
        for(unsigned y = 0; y < h; ++y) {
            std::int64_t predx = ref_le[y];
            std::int64_t wxy = 0;
            for(unsigned x = 0; x < w; ++x) {
                predx += le[y];
                ref_up[x] += up[x];
                original[y * w + x] = (std::int64_t)(((predx << ishift_y) + (ref_up[x] << ishift_x) + (wxy << fshift) + (std::int64_t(1) << (ishift_xy + fshift - 1))) >> (ishift_xy + fshift));
                wxy += wy[y];
            }
        }
    } else { // Angular
        const auto& d=angularDirections[mode];
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
            const int dx=((y+1)*d[2])>>d[3],dy=((x+1)*d[4])>>d[5];
            const int ox=(((y+1)*d[2]*32)>>d[3])-dx*32,oy=(((x+1)*d[4]*32)>>d[5])-dy*32;
            bool horizontal;int base,offset;
            if(d[1]<0){horizontal=d[0]==0;base=horizontal?int(x)+dx:int(y)+dy;offset=horizontal?ox:oy;}
            else {const int ix=int(x)-dx,iy=int(y)-dy;horizontal=iy<=-1;base=horizontal?ix:iy;offset=horizontal?ox:oy;}
            const bool edge=d[0]==0?y==0:x==0;
            const unsigned filter=mipf?(w*h<=64?(edge?3u:2u):(edge?2u:1u)):0u;
            const int direction=d[1]<0?1:-1;std::int64_t sum=filter==3?256:512;
            for(int k=0;k<8;++k)sum+=std::int64_t(reference(horizontal,base+(k-3)*direction))*iipAngularFilters[filter][offset][k];
            original[y*w+x]=sum>>(filter==3?9:10);
        }
    }
    std::vector<std::int64_t> paddedLeft(h+4),paddedTop(w+4);
    for(unsigned y=0;y<h;++y)paddedLeft[y+2]=c[y+1];
    for(unsigned x=0;x<w;++x)paddedTop[x+2]=r[x+1];
    paddedLeft[0]=paddedLeft[1]=paddedTop[0]=paddedTop[1]=r[0];
    paddedLeft[h+2]=paddedLeft[h+3]=c[h];paddedTop[w+2]=paddedTop[w+3]=r[w];
    if(trace)trace->beforeRefinement.assign(original.begin(),original.end());
    std::vector<unsigned> out(w*h);
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
        const int coefficient=(x<=1 || y<=1)?10:13,destination=(x<=1 || y<=1)?216:204,distance=(x==0 || y==0)?1:0;
        const auto references=paddedLeft[y+distance]+paddedLeft[y+4-distance]+paddedTop[x+distance]+paddedTop[x+4-distance];
        const auto value=(references*coefficient+original[y*w+x]*destination+128)>>8;
        if(trace)trace->beforeClip[y*w+x]=std::int32_t(value);
        out[y*w+x]=unsigned(std::clamp(value,std::int64_t(0),std::int64_t(maximum)));
    }
    return out;
}
inline std::vector<unsigned> improvedDcIntraPrediction(const SamplePlane& plane,unsigned x0,unsigned y0,unsigned w,unsigned h,IntraPredictionTrace* trace=nullptr) {
    if(w<4 || h<4 || w>64 || h>64 || (w&(w-1)) || (h&(h-1)) || x0>=plane.width() || y0>=plane.height() || w>plane.width()-x0 || h>plane.height()-y0)throw std::invalid_argument("Unsupported improved DC prediction inputs");
    const unsigned midpoint=1u<<(plane.bitDepth()-1),maximum=(1u<<plane.bitDepth())-1;
    std::vector<unsigned> r(2*w+1,midpoint),c(2*h+1,midpoint);bool top=false,left=false;
    auto fill=[&](std::vector<unsigned>& refs,unsigned n,bool horizontal,bool& available){for(unsigned i=1;i<=2*n;++i){auto v=plane.sample(horizontal?int(x0+i-1):int(x0)-1,horizontal?int(y0)-1:int(y0+i-1));if(i<=n){if(v){refs[i]=*v;available=true;}}else refs[i]=(v && available)?*v:refs[i-1];}};
    fill(r,w,true,top);fill(c,h,false,left);const auto corner=plane.sample(int(x0)-1,int(y0)-1);r[0]=c[0]=corner?*corner:top?r[1]:left?c[1]:midpoint;
    captureIntraReferences(trace,plane,x0,y0,w,h,0,false,false,true,false,r,c);
    std::int64_t sumTop=0,sumLeft=0;for(unsigned i=1;i<=w;++i)sumTop+=r[i];for(unsigned i=1;i<=h;++i)sumLeft+=c[i];
    const std::int64_t base=top && left?((sumTop+sumLeft+(w+h)/2)*(4096/(w+h)))>>12:top?(sumTop+w/2)/w:left?(sumLeft+h/2)/h:midpoint;
    std::vector<std::int64_t> original(w*h,base);auto put=[&](unsigned x,unsigned y,std::int64_t value){original[y*w+x]=value;};
    put(0,0,(base*126+(c[0]+c[2]+r[2])*18+(c[1]+r[1])*38+128)>>8);
    put(1,0,(base*169+(r[1]+r[3])*18+r[2]*38+c[1]*13+128)>>8);
    put(0,1,(base*169+(c[1]+c[3])*18+c[2]*38+r[1]*13+128)>>8);
    put(1,1,(base*230+r[2]*13+c[2]*13+128)>>8);
    for(unsigned x=2;x<w;++x){put(x,0,(base*182+(r[x]+r[x+2])*18+r[x+1]*38+128)>>8);put(x,1,(base*243+r[x+1]*13+128)>>8);}
    for(unsigned y=2;y<h;++y){put(0,y,(base*182+(c[y]+c[y+2])*18+c[y+1]*38+128)>>8);put(1,y,(base*243+c[y+1]*13+128)>>8);}
    std::vector<std::int64_t> paddedLeft(h+4),paddedTop(w+4);for(unsigned y=0;y<h;++y)paddedLeft[y+2]=c[y+1];for(unsigned x=0;x<w;++x)paddedTop[x+2]=r[x+1];paddedLeft[0]=paddedLeft[1]=paddedTop[0]=paddedTop[1]=r[0];paddedLeft[h+2]=paddedLeft[h+3]=c[h];paddedTop[w+2]=paddedTop[w+3]=r[w];
    if(trace)trace->beforeRefinement.assign(original.begin(),original.end());
    std::vector<unsigned> out(w*h);for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){const int coefficient=(x<=1 || y<=1)?10:13,destination=(x<=1 || y<=1)?216:204,distance=(x==0 || y==0)?1:0;const auto references=paddedLeft[y+distance]+paddedLeft[y+4-distance]+paddedTop[x+distance]+paddedTop[x+4-distance];const auto value=(references*coefficient+original[y*w+x]*destination+128)>>8;if(trace)trace->beforeClip[y*w+x]=std::int32_t(value);
        out[y*w+x]=unsigned(std::clamp(value,std::int64_t(0),std::int64_t(maximum)));}
    return out;
}
// Caller supplies a plane restricted to available references in the current patch.
inline std::vector<unsigned> ordinaryIntraPrediction(const SamplePlane& plane,unsigned x0,unsigned y0,unsigned w,unsigned h,unsigned mode,bool mipf,bool ipf,bool chroma=false,IntraPredictionTrace* trace=nullptr) {
    if(w<4 || h<4 || w>64 || h>64 || (w&(w-1)) || (h&(h-1)) || x0>=plane.width() || y0>=plane.height() || w>plane.width()-x0 || h>plane.height()-y0 || mode>=66 || mode==33)throw std::invalid_argument("Unsupported ordinary prediction inputs");
    const unsigned midpoint=1u<<(plane.bitDepth()-1),maximum=(1u<<plane.bitDepth())-1;
    std::vector<unsigned> r(2*w+1,midpoint),c(2*h+1,midpoint);bool top=false,left=false;
    auto fill=[&](std::vector<unsigned>& refs,unsigned n,bool horizontal,bool& available){
        for(unsigned i=1;i<=2*n;++i){auto v=plane.sample(horizontal?int(x0+i-1):int(x0)-1,horizontal?int(y0)-1:int(y0+i-1));
            if(i<=n){if(v){refs[i]=*v;available=true;}}
            else refs[i]=(v && available)?*v:refs[i-1];
        }
    };
    fill(r,w,true,top);fill(c,h,false,left);
    unsigned sumTop=0,sumLeft=0;for(unsigned i=1;i<=w;++i)sumTop+=r[i];for(unsigned i=1;i<=h;++i)sumLeft+=c[i];
    const unsigned dc=top && left?((sumTop+sumLeft+(w+h)/2)*(4096/(w+h)))>>12:top?(sumTop+w/2)/w:left?(sumLeft+h/2)/h:midpoint;
    const auto corner=plane.sample(int(x0)-1,int(y0)-1);r[0]=c[0]=corner?*corner:top?r[1]:left?c[1]:midpoint;
    captureIntraReferences(trace,plane,x0,y0,w,h,mode,mipf,ipf,false,chroma,r,c);
    auto reference=[&](bool horizontal,int index){const auto& a=horizontal?r:c;const auto& b=horizontal?c:r;if(index<0){if(index<-2)throw std::runtime_error("Angular reference index outside normative range");return b[-index];}return a[std::min(std::size_t(index),a.size()-1)];};
    constexpr int weights[5][10]={{24,6,2,0,0,0,0,0,0,0},{44,25,14,8,4,2,1,1,0,0},{40,27,19,13,9,6,4,3,2,1},{36,27,21,16,12,9,7,5,4,3},{52,44,37,31,26,22,18,15,13,11}};
    auto weight=[&](unsigned n,unsigned i){unsigned row=0;while(n>4){n>>=1;++row;}return i<10?weights[row][i]:0;};
    const auto& d=angularDirections[mode];std::vector<unsigned> out(w*h);
    auto log2=[](unsigned n){unsigned v=0;while(n>1){n>>=1;++v;}return v;};
    const std::int64_t ia=r[w],ib=c[h];std::int64_t ic=(ia+ib+1)>>1;
    if(mode==2 && w!=h){constexpr int bw[3]={21,13,7};const auto ratio=log2(std::max(w,h)/std::min(w,h));if(ratio>3)throw std::runtime_error("Unsupported bilinear aspect ratio");const auto shift=log2(std::min(w,h));ic=((ia*w+ib*h)*bw[ratio-1]+(std::int64_t(1)<<(shift+5)))>>(shift+6);}
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
        std::int64_t value;
        if(mode==0)value=dc;
        else if(mode==12)value=r[x+1];
        else if(mode==24)value=c[y+1];
        else if(mode==1) {
            constexpr int multipliers[5]={13,17,5,11,23},shifts[5]={7,10,11,15,19};
            const unsigned halfW=w>>1,halfH=h>>1,lw=log2(w),lh=log2(h);std::int64_t gradientX=0,gradientY=0;
            for(unsigned i=1;i<=halfW;++i)gradientX+=std::int64_t(i)*(std::int64_t(r[halfW+i])-r[halfW-i]);
            for(unsigned i=1;i<=halfH;++i)gradientY+=std::int64_t(i)*(std::int64_t(c[halfH+i])-c[halfH-i]);
            const std::int64_t a=(std::int64_t(r[w])+c[h])<<4;
            const std::int64_t b=((gradientX<<5)*multipliers[lw-2]+(std::int64_t(1)<<(shifts[lw-2]-1)))>>shifts[lw-2];
            const std::int64_t cv=((gradientY<<5)*multipliers[lh-2]+(std::int64_t(1)<<(shifts[lh-2]-1)))>>shifts[lh-2];
            value=(a-std::int64_t(halfW-1)*b-std::int64_t(halfH-1)*cv+16+std::int64_t(x)*b+std::int64_t(y)*cv)>>5;
        } else if(mode==2) {
            value=((ia-c[y+1])*(x+1)*h+(ib-r[x+1])*(y+1)*w+std::int64_t(r[x+1]+c[y+1])*w*h+(2*ic-ia-ib)*x*y+w*h)>>(log2(w)+log2(h)+1);
        } else {
        int dx=((y+1)*d[2])>>d[3],dy=((x+1)*d[4])>>d[5];
        int ox=(((y+1)*d[2]*32)>>d[3])-dx*32,oy=(((x+1)*d[4]*32)>>d[5])-dy*32;
        bool horizontal=d[1]<0?d[0]==0:int(y)-dy<=-1;
        int index=horizontal?int(x)+(d[1]<0?dx:-dx):int(y)+(d[1]<0?dy:-dy),offset=horizontal?ox:oy;
        const bool edge=d[0]==0?y<=unsigned(chroma):x<=unsigned(chroma);const unsigned f=mipf?(w*h<=(chroma?32u:64u)?(edge?3:2):(edge?2:1)):0;
        const int direction=d[1]<0?1:-1;std::int64_t sum=f==3?32:64;
        for(int k=0;k<4;++k)sum+=std::int64_t(reference(horizontal,index+1+(k-1)*direction))*angularFilters[f][offset][k];
        value=sum>>(f==3?6:7);
        }
        if(trace)trace->beforeRefinement[y*w+x]=std::int32_t(value);
        // IPF consumes orgPredMatrix, before the final pixel clipping.
        if(ipf && !chroma){const bool useLeft=mode<=18 || (mode>=34 && mode<=50);const int wx=useLeft?weight(w,x):0,wy=mode<=2 || !useLeft?weight(h,y):0;value=(wx*std::int64_t(c[y+1])+wy*std::int64_t(r[x+1])+(64-wx-wy)*value+32)>>6;}
        else if(ipf && chroma && (mode==24 || mode==12)){const int wx=mode==12?weight(w,x):0,wy=mode==24?weight(h,y):0;value=(wx*std::int64_t(c[y+1])+wy*std::int64_t(r[x+1])+(64-wx-wy)*value+32)>>6;}
        if(trace)trace->beforeClip[y*w+x]=std::int32_t(value);
        out[y*w+x]=unsigned(std::clamp(value,std::int64_t(0),std::int64_t(maximum)));
    }
    return out;
}
inline std::vector<unsigned> tscpmIntraPrediction(
    const SamplePlane& lumaPlane,
    const SamplePlane& chromaPlane,
    unsigned xLuma, unsigned yLuma,
    unsigned xChroma, unsigned yChroma,
    unsigned wChroma, unsigned hChroma,
    unsigned mode,
    unsigned bitDepth,
    bool ipf = false, IntraPredictionTrace* trace = nullptr)
{
    constexpr int divTable[64] = {
        65536, 32768, 21845, 16384, 13107, 10922, 9362, 8192, 7281, 6553, 5957, 5461, 5041, 4681, 4369, 4096, 3855, 3640,
        3449,  3276,  3120,  2978,  2849,  2730,  2621, 2520, 2427, 2340, 2259, 2184, 2114, 2048, 1985, 1927, 1872, 1820,
        1771,  1724,  1680,  1638,  1598,  1560,  1524, 1489, 1456, 1424, 1394, 1365, 1337, 1310, 1285, 1260, 1236, 1213,
        1191,  1170,  1149,  1129,  1110,  1092,  1074, 1057, 1040, 1024
    };

    const unsigned wLuma = wChroma * 2, hLuma = hChroma * 2;
    captureIntraReferences(trace,chromaPlane,xChroma,yChroma,wChroma,hChroma,mode,false,ipf,false,true);
    bool isAbove = yChroma > 0 && chromaPlane.sample(int(xChroma), int(yChroma) - 1).has_value();
    bool isLeft = xChroma > 0 && chromaPlane.sample(int(xChroma) - 1, int(yChroma)).has_value();

    if (mode == 8) { // IPD_TSCPM_T_C
        isLeft = false;
    } else if (mode == 7) { // IPD_TSCPM_L_C
        isAbove = false;
    }

    auto getSrcPixel = [&](int idx, bool above) -> int {
        if (above) {
            if (!isAbove) return 1 << (bitDepth - 1);
            int i = idx;
            auto s0 = lumaPlane.sample(int(xLuma + 2 * i), int(yLuma) - 1);
            auto s1 = lumaPlane.sample(int(xLuma + 2 * i + 1), int(yLuma) - 1);
            int p0 = s0 ? *s0 : (1 << (bitDepth - 1));
            int p1 = s1 ? *s1 : p0;
            if (i == 0 && !isLeft) {
                return (3 * p0 + p1 + 2) >> 2;
            } else {
                auto sm1 = lumaPlane.sample(int(xLuma + 2 * i - 1), int(yLuma) - 1);
                int pm1 = sm1 ? *sm1 : p0;
                return (2 * p0 + pm1 + p1 + 2) >> 2;
            }
        } else {
            if (!isLeft) return 1 << (bitDepth - 1);
            int j = idx;
            auto s0 = lumaPlane.sample(int(xLuma) - 1, int(yLuma + 2 * j));
            auto s1 = lumaPlane.sample(int(xLuma) - 1, int(yLuma + 2 * j + 1));
            int p0 = s0 ? *s0 : (1 << (bitDepth - 1));
            int p1 = s1 ? *s1 : p0;
            return (p0 + p1 + 1) >> 1;
        }
    };

    int refLuma[4] = { -1, -1, -1, -1 };
    int refChroma[4] = { -1, -1, -1, -1 };

    switch (mode) {
    case 5: { // IPD_TSCPM_C
        unsigned minDim = isLeft && isAbove ? std::min(hChroma, wChroma) : (isLeft ? hChroma : wChroma);
        int idx = (minDim - 1) * wChroma / minDim;
        if (isAbove) {
            refLuma[0] = getSrcPixel(0, true);
            refChroma[0] = int(*chromaPlane.sample(int(xChroma), int(yChroma) - 1));
            refLuma[1] = getSrcPixel(idx, true);
            refChroma[1] = int(*chromaPlane.sample(int(xChroma + idx), int(yChroma) - 1));
            if (!isLeft && wChroma >= 4) {
                unsigned step = wChroma >> 2;
                for (unsigned i = 0; i < 4; ++i) {
                    refLuma[i] = getSrcPixel(int(i * step), true);
                    refChroma[i] = int(*chromaPlane.sample(int(xChroma + i * step), int(yChroma) - 1));
                }
            }
        }
        if (isLeft) {
            int idy = (minDim - 1) * hChroma / minDim;
            refLuma[2] = getSrcPixel(0, false);
            refChroma[2] = int(*chromaPlane.sample(int(xChroma) - 1, int(yChroma)));
            refLuma[3] = getSrcPixel(idy, false);
            refChroma[3] = int(*chromaPlane.sample(int(xChroma) - 1, int(yChroma + idy)));
            if (!isAbove && hChroma >= 4) {
                unsigned step = hChroma >> 2;
                for (unsigned i = 0; i < 4; ++i) {
                    refLuma[i] = getSrcPixel(int(i * step), false);
                    refChroma[i] = int(*chromaPlane.sample(int(xChroma) - 1, int(yChroma + i * step)));
                }
            }
        }
        break;
    }
    case 6: { // IPD_TSCPM_LT_C
        if (isAbove) {
            int idx1 = (3 * wChroma) >> 3, idx2 = (5 * wChroma) >> 3;
            refLuma[0] = getSrcPixel(idx1, true);
            refChroma[0] = int(*chromaPlane.sample(int(xChroma + idx1), int(yChroma) - 1));
            refLuma[1] = getSrcPixel(idx2, true);
            refChroma[1] = int(*chromaPlane.sample(int(xChroma + idx2), int(yChroma) - 1));
            if (!isLeft && wChroma >= 4) {
                unsigned step = wChroma >> 2, start = step >> 1;
                for (unsigned i = 0; i < 4; ++i) {
                    refLuma[i] = getSrcPixel(int(i * step + start), true);
                    refChroma[i] = int(*chromaPlane.sample(int(xChroma + i * step + start), int(yChroma) - 1));
                }
            }
        }
        if (isLeft) {
            int idx1 = (3 * hChroma) >> 3, idx2 = (5 * hChroma) >> 3;
            refLuma[2] = getSrcPixel(idx1, false);
            refChroma[2] = int(*chromaPlane.sample(int(xChroma) - 1, int(yChroma + idx1)));
            refLuma[3] = getSrcPixel(idx2, false);
            refChroma[3] = int(*chromaPlane.sample(int(xChroma) - 1, int(yChroma + idx2)));
            if (!isAbove && hChroma >= 4) {
                unsigned step = hChroma >> 2, start = step >> 1;
                for (unsigned i = 0; i < 4; ++i) {
                    refLuma[i] = getSrcPixel(int(i * step + start), false);
                    refChroma[i] = int(*chromaPlane.sample(int(xChroma) - 1, int(yChroma + i * step + start)));
                }
            }
        }
        break;
    }
    case 8: { // IPD_TSCPM_T_C
        isLeft = false;
        if (isAbove && wChroma >= 4) {
            unsigned step = wChroma >> 2;
            for (unsigned i = 0; i < 4; ++i) {
                refLuma[i] = getSrcPixel(int(i * step), true);
                refChroma[i] = int(*chromaPlane.sample(int(xChroma + i * step), int(yChroma) - 1));
            }
        }
        break;
    }
    case 7: { // IPD_TSCPM_L_C
        isAbove = false;
        if (isLeft && hChroma >= 4) {
            unsigned step = hChroma >> 2;
            for (unsigned i = 0; i < 4; ++i) {
                refLuma[i] = getSrcPixel(int(i * step), false);
                refChroma[i] = int(*chromaPlane.sample(int(xChroma) - 1, int(yChroma + i * step)));
            }
        }
        break;
    }
    }

    int xMin = 0, xMax = 0, yMin = 0, yMax = 0;
    if ((isAbove && isLeft) || (isAbove && !isLeft && wChroma >= 4) || (isLeft && !isAbove && hChroma >= 4)) {
        int minGrp[2] = { 0, 2 };
        int maxGrp[2] = { 1, 3 };
        if (refLuma[minGrp[0]] > refLuma[minGrp[1]]) std::swap(minGrp[0], minGrp[1]);
        if (refLuma[maxGrp[0]] > refLuma[maxGrp[1]]) std::swap(maxGrp[0], maxGrp[1]);
        if (refLuma[minGrp[0]] > refLuma[maxGrp[1]]) std::swap(minGrp, maxGrp);
        if (refLuma[minGrp[1]] > refLuma[maxGrp[0]]) std::swap(minGrp[1], maxGrp[0]);

        xMin = (refLuma[minGrp[0]] + refLuma[minGrp[1]] + 1) >> 1;
        yMin = (refChroma[minGrp[0]] + refChroma[minGrp[1]] + 1) >> 1;
        xMax = (refLuma[maxGrp[0]] + refLuma[maxGrp[1]] + 1) >> 1;
        yMax = (refChroma[maxGrp[0]] + refChroma[maxGrp[1]] + 1) >> 1;
    } else if (isAbove) {
        xMax = xMin = refLuma[0]; yMax = yMin = refChroma[0];
        for (int k = 1; k < 2; ++k) {
            if (refLuma[k] > xMax) { xMax = refLuma[k]; yMax = refChroma[k]; }
            if (refLuma[k] < xMin) { xMin = refLuma[k]; yMin = refChroma[k]; }
        }
    } else if (isLeft) {
        xMax = xMin = refLuma[2]; yMax = yMin = refChroma[2];
        for (int k = 3; k < 4; ++k) {
            if (refLuma[k] > xMax) { xMax = refLuma[k]; yMax = refChroma[k]; }
            if (refLuma[k] < xMin) { xMin = refLuma[k]; yMin = refChroma[k]; }
        }
    }

    int a = 0, shift = 16, b = 0;
    if (isLeft || isAbove) {
        int diff = xMax - xMin;
        int add = 0, shiftDiv = 0;
        if (diff > 64) {
            shiftDiv = bitDepth > 8 ? bitDepth - 6 : 2;
            add = shiftDiv ? 1 << (shiftDiv - 1) : 0;
            diff = (diff + add) >> shiftDiv;
        }
        if (diff > 0) {
            a = ((yMax - yMin) * divTable[diff - 1] + add) >> shiftDiv;
        }
        b = yMin - int((std::int64_t(a) * xMin) >> shift);
    } else {
        a = 0;
        b = 1 << (bitDepth - 1);
        shift = 0;
    }

    if(trace){
        trace->tscpm.emplace();auto& model=*trace->tscpm;model.a=a;model.b=b;model.shift=shift;
        for(unsigned i=0;i<4;++i){if(refLuma[i]>=0)model.lumaReferences[i]=refLuma[i];if(refChroma[i]>=0)model.chromaReferences[i]=refChroma[i];}
    }
    const int maxVal = (1 << bitDepth) - 1;
    std::vector<int> predLinear(wLuma * hLuma);
    for (unsigned y = 0; y < hLuma; ++y) {
        for (unsigned x = 0; x < wLuma; ++x) {
            // The current decoded luma owner is input to the cross-component
            // model, independently of its availability as an external neighbor.
            auto sample = lumaPlane.decodedSample(int(xLuma + x), int(yLuma + y));
            int pSrc = sample ? *sample : (1 << (bitDepth - 1));
            int tempVal = int(((std::int64_t(a) * pSrc) >> (shift >= 0 ? shift : 0)) + b);
            predLinear[y * wLuma + x] = std::clamp(tempVal, 0, maxVal);
        }
    }

    if(trace)trace->tscpm->linearPrediction.assign(predLinear.begin(),predLinear.end());
    std::vector<unsigned> out(wChroma * hChroma);
    for (unsigned j = 0; j < hChroma; ++j) {
        for (unsigned i = 0; i < wChroma; ++i) {
            int tempVal;
            if (i == 0) {
                tempVal = (predLinear[2 * j * wLuma + 2 * i] + predLinear[(2 * j + 1) * wLuma + 2 * i] + 1) >> 1;
            } else {
                tempVal = (predLinear[2 * j * wLuma + 2 * i] * 2 + predLinear[2 * j * wLuma + 2 * i + 1] + predLinear[2 * j * wLuma + 2 * i - 1]
                         + predLinear[(2 * j + 1) * wLuma + 2 * i] * 2 + predLinear[(2 * j + 1) * wLuma + 2 * i + 1] + predLinear[(2 * j + 1) * wLuma + 2 * i - 1]
                         + 4) >> 3;
            }
            out[j * wChroma + i] = unsigned(std::clamp(tempVal, 0, maxVal));
        }
    }
    if(trace)trace->beforeRefinement.assign(out.begin(),out.end());
    if (ipf) {
        constexpr int ipfWeights[5][10] = {
            { 24,  6,  2,  0,  0,  0,  0,  0,  0,  0 },
            { 44, 25, 14,  8,  4,  2,  1,  1,  0,  0 },
            { 40, 27, 19, 13,  9,  6,  4,  3,  2,  1 },
            { 36, 27, 21, 16, 12,  9,  7,  5,  4,  3 },
            { 52, 44, 37, 31, 26, 22, 18, 15, 13, 11 }
        };
        auto log2 = [](unsigned n){ unsigned v=0; while(n>1){n>>=1; ++v;} return v; };
        if (mode == 7) {
            int idx_h = int(log2(hChroma)) - 2;
            if (idx_h >= 0 && idx_h <= 4) {
                const int* filter = ipfWeights[idx_h];
                std::vector<int> srcUp(wChroma);
                for (unsigned i = 0; i < wChroma; ++i) {
                    auto s = chromaPlane.sample(int(xChroma + i), int(yChroma) - 1);
                    srcUp[i] = s ? *s : (1 << (bitDepth - 1));
                }
                for (unsigned j = 0; j < hChroma; ++j) {
                    int coeffTop = j < 10 ? filter[j] : 0;
                    int coeffCur = 64 - coeffTop;
                    for (unsigned i = 0; i < wChroma; ++i) {
                        int val = (coeffTop * srcUp[i] + coeffCur * int(out[j * wChroma + i]) + 32) >> 6;
                        out[j * wChroma + i] = unsigned(std::clamp(val, 0, maxVal));
                    }
                }
            }
        } else if (mode == 8) {
            int idx_w = int(log2(wChroma)) - 2;
            if (idx_w >= 0 && idx_w <= 4) {
                const int* filter = ipfWeights[idx_w];
                std::vector<int> srcLe(hChroma);
                for (unsigned j = 0; j < hChroma; ++j) {
                    auto s = chromaPlane.sample(int(xChroma) - 1, int(yChroma + j));
                    srcLe[j] = s ? *s : (1 << (bitDepth - 1));
                }
                for (unsigned j = 0; j < hChroma; ++j) {
                    for (unsigned i = 0; i < wChroma; ++i) {
                        int coeffLeft = i < 10 ? filter[i] : 0;
                        int coeffCur = 64 - coeffLeft;
                        int val = (coeffLeft * srcLe[j] + coeffCur * int(out[j * wChroma + i]) + 32) >> 6;
                        out[j * wChroma + i] = unsigned(std::clamp(val, 0, maxVal));
                    }
                }
            }
        }
    }
    if(trace)trace->beforeClip.assign(out.begin(),out.end());
    return out;
}
}
