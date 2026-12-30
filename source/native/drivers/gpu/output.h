// GpuHead routing stays below the scene recorder. A single monitor still
// takes the original contiguous span path, without a per-pixel lookup.
#include "../../../display/span.h"
typedef struct { Display fb; unsigned x,y; } GpuHead;
static struct {
    GpuHead heads[8];
    unsigned count,primary,wall_w,wall_h;
} outputs;
static unsigned raster_origin;

static inline int output_contains(const GpuHead *o,unsigned x,unsigned y){
    return x-o->x<o->fb.width&&y-o->y<o->fb.height;
}
static inline const GpuHead *output_at(int x,int y){
    for(unsigned i=0;i<outputs.count;i++)
        if(output_contains(outputs.heads+i,x,y))return outputs.heads+i;
    return (const GpuHead *)0;
}
static inline int output_bound(int v,int low,int high){
    return v<low?low:v>high?high:v;
}
static void output_center(int *x,int *y){
    if(!outputs.count){*x=screen.width/2;*y=screen.height/2;return;}
    const GpuHead *o=outputs.heads+outputs.primary;
    *x=o->x+o->fb.width/2;*y=o->y+o->fb.height/2;
}
// Walk only the seams crossed by this HID report. A nearest-point clamp
// can jump through an empty corner to a different monitor at high speed.
// The first edge is measured from pixel centres in half-pixel units.
#include "../../input_prefs.h"
static void output_move(int *x,int *y,int dx,int dy){
    int scale=1+controls[0];
    if(controls[1]&&(dx>4||dx< -4||dy>4||dy< -4))scale++;
    dx=(int)(((long long)dx*scale+(dx>0?1:-1))/2);
    dy=(int)(((long long)dy*scale+(dy>0?1:-1))/2);
    if(outputs.count<2){
        *x=output_bound(*x+dx,0,(int)screen.width-1);
        *y=output_bound(*y+dy,0,(int)screen.height-1);
        return;
    }
    const GpuHead *o=output_at(*x,*y);
    if(!o){output_center(x,y);o=outputs.heads+outputs.primary;}
    int tx=*x+dx,ty=*y+dy;
    // At each transition we either enter a new rectangle or lose one
    // component against a wall. Motion never reverses on either axis.
    for(unsigned step=0;step<=outputs.count+1;step++){
        if(output_contains(o,tx,ty)){*x=tx;*y=ty;return;}
        int l=o->x,r=l+(int)o->fb.width-1,t=o->y,b=t+(int)o->fb.height-1;
        int sx=tx>=*x?1:-1,sy=ty>=*y?1:-1;
        int ax=(tx-*x)*sx,ay=(ty-*y)*sy;
        int ex=sx>0?r:l,ey=sy>0?b:t;
        int hx=2*sx*(ex-*x)+1,hy=2*sy*(ey-*y)+1;
        if((int64_t)hx*ay<=(int64_t)hy*ax){
            int offset=ay?(int)(((int64_t)hx*ay+ax)/(2*ax)):0;
            *y=output_bound(*y+sy*offset,t,b);
            const GpuHead *next=output_at(ex+sx,*y);
            if(next){*x=ex+sx;o=next;}
            else *x=tx=ex; // a blocked X still allows vertical motion
        }else{
            int offset=ax?(int)(((int64_t)hy*ax+ay)/(2*ay)):0;
            *x=output_bound(*x+sx*offset,l,r);
            const GpuHead *next=output_at(*x,ey+sy);
            if(next){*y=ey+sy;o=next;}
            else *y=ty=ey;
        }
    }
}
static void output_span(unsigned x,unsigned y,const uint32_t *src,const uint32_t *old,unsigned n){
    for(unsigned i=0;i<outputs.count;i++){
        const GpuHead *o=outputs.heads+i;
        if(y-o->y>=o->fb.height)continue;
        unsigned l=x>o->x?x:o->x,r=o->x+o->fb.width;
        if(r>x+n)r=x+n;
        if(l>=r)continue;
        display_write(&o->fb,l-o->x,y-o->y,src+(l-x),old?old+(l-x):NULL,r-l);
    }
}
// Tile the immutable wallpaper from the boot mode. Never read pixels
// back from WC device memory or allocate a virtual-desktop-sized bitmap.
static void output_background(const uint32_t *base,unsigned x,unsigned y,unsigned n,uint32_t *row){
    unsigned w=outputs.wall_w;
    const uint32_t *p=base+(uint64_t)(y%outputs.wall_h)*w;
    x%=w;
    for(unsigned k=0;k<n;k++){
        row[k]=p[x++];
        if(x==w)x=0;
    }
}
#define NATIVE_OUTPUT 1
