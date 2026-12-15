#include <x264.h>
#include <sys/resource.h>
static x264_t *enc;
static x264_picture_t pic,out;
static x264_nal_t *nal;
static int count;
static FILE *raw,*idx;
static void init_video(void){
 x264_param_t p;
 if(x264_param_default_preset(&p,"veryfast","zerolatency"))exit(2);
 p.i_threads=1;p.i_lookahead_threads=1;p.i_frame_reference=1;
 p.i_width=W;p.i_height=H;p.i_csp=X264_CSP_I420;p.i_fps_num=FPS;p.i_fps_den=1;
 p.i_timebase_num=1;p.i_timebase_den=FPS;p.b_vfr_input=0;
 p.i_keyint_max=FPS*2;p.b_repeat_headers=0;p.b_annexb=0;
 p.rc.i_rc_method=X264_RC_CRF;p.rc.f_rf_constant=16;p.i_log_level=X264_LOG_WARNING;
 p.vui.i_colmatrix=6;p.vui.i_transfer=1;p.vui.i_colorprim=1;
 if(x264_param_apply_profile(&p,"main"))exit(3);
 enc=x264_encoder_open(&p);if(!enc||x264_picture_alloc(&pic,p.i_csp,W,H))exit(4);
 raw=fopen("frames.bin","wb");idx=fopen("frames.txt","w");if(!raw||!idx)exit(5);
 if(x264_encoder_headers(enc,&nal,&count)<0)exit(6);
 for(int i=0;i<count;i++)if(nal[i].i_type==7||nal[i].i_type==8){
 for(int j=4;j<nal[i].i_payload;j++)fprintf(idx,"%02x",nal[i].p_payload[j]);fputc(10,idx);}
}
static void push_video(unsigned char *pixels,int frame){
 for(int y=0;y<H;y+=2)for(int x=0;x<W;x+=2){
 int r=0,g=0,b=0;
 for(int j=y;j<y+2;j++)for(int i=x;i<x+2;i++){
 unsigned char *a=pixels+(W*j+i)*4;
 r+=a[2];g+=a[1];b+=a[0];pic.img.plane[0][j*pic.img.i_stride[0]+i]=16+((66*a[2]+129*a[1]+25*a[0]+128)>>8);}
 pic.img.plane[1][(y/2)*pic.img.i_stride[1]+x/2]=128+((-38*r-74*g+112*b+512)>>10);
 pic.img.plane[2][(y/2)*pic.img.i_stride[2]+x/2]=128+((112*r-94*g-18*b+512)>>10);
 }
 pic.i_pts=frame;int n=x264_encoder_encode(enc,&nal,&count,&pic,&out);
 if(n<=0||fwrite(nal[0].p_payload,1,n,raw)!=(size_t)n)exit(7);
 fprintf(idx,"%d %d\n",n,out.b_keyframe);
}
static void end_video(void){
 if(x264_encoder_delayed_frames(enc)||fclose(raw)||fclose(idx))exit(8);
 x264_encoder_close(enc);x264_picture_clean(&pic);
 struct rusage u;getrusage(RUSAGE_SELF,&u);fprintf(stderr,"RSS peak %ld KiB\n",u.ru_maxrss);
}
