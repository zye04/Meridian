// GPU cloud reference path tracer. args: in out.ppm W seconds yaw pitch sunaz sunel [height x fov] ; env R (refine), D (detail amount), TAU
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <vector>
#define CK(x) do{auto e_=(x);if(int(e_)){fprintf(stderr,"error %d at line %d\n",int(e_),__LINE__);exit(1);}}while(0)
#define HD __host__ __device__
typedef float3 V;HD V v3(float a,float b,float c){return make_float3(a,b,c);}HD V operator+(V a,V b){return v3(a.x+b.x,a.y+b.y,a.z+b.z);}HD V operator-(V a,V b){return v3(a.x-b.x,a.y-b.y,a.z-b.z);}HD V operator*(V a,float s){return v3(a.x*s,a.y*s,a.z*s);}HD V operator*(V a,V b){return v3(a.x*b.x,a.y*b.y,a.z*b.z);}
HD float dot(V a,V b){return a.x*b.x+a.y*b.y+a.z*b.z;}HD V nrm(V a){return a*(1/sqrtf(dot(a,a)));}HD V crs(V a,V b){return v3(a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x);}
struct Rng{uint64_t s;HD float operator()(){s=s*6364136223846793005ull+1442695040888963407ull;uint32_t x=uint32_t(((s>>18)^s)>>27),r=s>>59;x=(x>>r)|(x<<((-r)&31));return (x>>8)*(1.f/16777216);}};
struct G{bool raw;int N,K,F,FN,FK,B,Nb,Kb;float dx,dz,fdx,fdz,detail;cudaTextureObject_t coarse,fine;float*maj;V sun;float gH,gD,aD,wD;};
__device__ uint32_t H(int x,int y,int z,int s){uint32_t h=x*0x8da6b343u^y*0xd8163841u^z*0xcb1ab31fu^s*0x9e3779b9u;h^=h>>16;h*=0x7feb352du;h^=h>>15;h*=0x846ca68bu;h^=h>>16;return h;}
__device__ V vn(V p,int s,int per){int i=floorf(p.x),j=floorf(p.y),k=floorf(p.z);float f=p.x-i,g=p.y-j,h=p.z-k;f=f*f*f*(f*(f*6-15)+10);g=g*g*g*(g*(g*6-15)+10);h=h*h*h*(h*(h*6-15)+10);V r=v3(0,0,0);for(int c=0;c<8;++c){float w=(c&1?f:1-f)*(c&2?g:1-g)*(c&4?h:1-h);int a=(i+(c&1))%per,b=(j+((c>>1)&1))%per;if(a<0)a+=per;if(b<0)b+=per;uint32_t q=H(a,b,k+(c>>2),s);r=r+v3((q&1023)/511.5f-1,((q>>10)&1023)/511.5f-1,((q>>20)&1023)/511.5f-1)*w;}return r;}
__device__ float ext(const G&c,V p){
 if(c.detail>0){float ex0=tex3D<float>(c.coarse,p.x/(c.N*c.dx),p.y/(c.N*c.dx),p.z/(c.K*c.dz));if(ex0<-.004f)return 0;
  float L=3*c.dx;int per=int(c.N*c.dx/L+.5f);L=c.N*c.dx/per;V d=v3(0,0,0);float a=.17f*L*c.detail;for(int o=0;o<6&&L>1.5f*c.fdx;++o){d=d+vn(p*(1/L),o,per)*a;L*=.5f;per*=2;a*=.63f;}p=p+d;} // Kolmogorov: displacement ~ L^(2/3)
 float q=tex3D<float>(c.coarse,p.x/(c.N*c.dx),p.y/(c.N*c.dx),p.z/(c.K*c.dz));if(q<=0)return 0;if(c.raw)return q;float lwc=q*1.05f,r=fmaxf(cbrtf(3*lwc/(4*3.14159f*1000*1.5e8f)),3e-6f);return 1.5f*lwc/(1000*r);}
__global__ void kBake(G c,float*o,int k){int i=blockIdx.x*blockDim.x+threadIdx.x,j=blockIdx.y*blockDim.y+threadIdx.y;if(i>=c.FN||j>=c.FN)return;o[size_t(j)*c.FN+i]=ext(c,v3((i+.5f)*c.fdx,(j+.5f)*c.fdx,(k+.5f)*c.fdz));}
__global__ void kMaj(G c){int i=blockIdx.x*blockDim.x+threadIdx.x,j=blockIdx.y*blockDim.y+threadIdx.y,k=blockIdx.z;if(i>=c.Nb||j>=c.Nb)return;float m=0;for(int z=-1;z<=c.B;++z)for(int y=-1;y<=c.B;++y)for(int x=-1;x<=c.B;++x)m=fmaxf(m,tex3D<float>(c.fine,(i*c.B+x+.5f)/c.FN,(j*c.B+y+.5f)/c.FN,(k*c.B+z+.5f)/c.FK));c.maj[(size_t(k)*c.Nb+j)*c.Nb+i]=m;}
__device__ float walk(const G&c,V o,V d,float tmax,Rng&r,float sc=1){float W=c.N*c.dx,top=c.K*c.dz,t=0;o.x-=W*floorf(o.x/W);o.y-=W*floorf(o.y/W);if(o.z<0||o.z>top){t=((o.z<0?0:top)-o.z)/d.z;if(t<0)return -1;t+=.05f;}
 float te=d.z>1e-6f?(top-o.z)/d.z:d.z<-1e-6f?-o.z/d.z:tmax;te=fminf(te,tmax);float cx=c.B*c.fdx,cz=c.B*c.fdz;
 for(int n=0;t<te&&n<20000;++n){V p=o+d*t;int i=floorf(p.x/cx),j=floorf(p.y/cx),k=floorf(p.z/cz);if(k<0||k>=c.Kb)return -1;auto ex=[](float q,float v,int c,float s){return v>1e-9f?((c+1)*s-q)/v:v<-1e-9f?(c*s-q)/v:1e9f;};float dt=fminf(ex(p.x,d.x,i,cx),fminf(ex(p.y,d.y,j,cx),ex(p.z,d.z,k,cz)))+.05f;
  float m=c.maj[(size_t(k)*c.Nb+(j&(c.Nb-1)))*c.Nb+(i&(c.Nb-1))]*sc;if(m<=0){t+=dt;continue;}float s=-logf(1-r())/m;if(s>=dt){t+=dt;continue;}t+=s;if(t>=te)return -1;V q=o+d*t;if(r()*m<sc*tex3D<float>(c.fine,q.x/W,q.y/W,q.z/top))return t;}return -1;}
// sunlight that gets through: ratio tracking, a fraction instead of a yes or no
__device__ float seen(const G&c,V o,V d,Rng&r,float sc=1){float W=c.N*c.dx,top=c.K*c.dz,t=0,T=1;o.x-=W*floorf(o.x/W);o.y-=W*floorf(o.y/W);float te=d.z>1e-6f?(top-o.z)/d.z:60000,cx=c.B*c.fdx,cz=c.B*c.fdz;te=fminf(te,90000);
 for(int n=0;t<te&&n<20000;++n){V p=o+d*t;int i=floorf(p.x/cx),j=floorf(p.y/cx),k=floorf(p.z/cz);if(k<0||k>=c.Kb)return T;auto ex=[](float q,float v,int c,float s){return v>1e-9f?((c+1)*s-q)/v:v<-1e-9f?(c*s-q)/v:1e9f;};float dt=fminf(ex(p.x,d.x,i,cx),fminf(ex(p.y,d.y,j,cx),ex(p.z,d.z,k,cz)))+.05f;
  float m=c.maj[(size_t(k)*c.Nb+(j&(c.Nb-1)))*c.Nb+(i&(c.Nb-1))]*sc;if(m<=0){t+=dt;continue;}float s=-logf(1-r())/m;if(s>=dt){t+=dt;continue;}t+=s;if(t>=te)return T;V q=o+d*t;T*=1-fminf(1.f,sc*tex3D<float>(c.fine,q.x/W,q.y/W,q.z/top)/m);if(T<.05f){if(r()<.5f)return 0;T*=2;}}return T;}
__device__ float hg(float g,float c){return (1-g*g)/(12.566371f*powf(1+g*g-2*g*c,1.5f));}
__device__ float phase(const G&c,float x,bool soft){return (1-c.wD)*hg(soft?fminf(c.gH,.9f):c.gH,x)+c.wD*hg(c.gD,x)*(1+c.aD*x*x)/(1+c.aD*(1+2*c.gD*c.gD)/3);} // soft: sun seen through a blurred peak after the first scattering
__device__ float pick(const G&c,Rng&r){if(r()<c.wD)for(int n=0;n<200;++n){float x=(1-c.gD*c.gD)/(1-c.gD+2*c.gD*r()),q=(1+c.gD*c.gD-x*x)/(2*c.gD);if(r()*(1+c.aD)<1+c.aD*q*q)return fminf(fmaxf(q,-1.f),1.f);}float x=(1-c.gH*c.gH)/(1-c.gH+2*c.gH*r());return fminf(fmaxf((1+c.gH*c.gH-x*x)/(2*c.gH),-1.f),1.f);}
__device__ V sky(const G&c,V d){if(d.z<0)return v3(.02f,.024f,.012f);float h=powf(1-d.z,4.f),x=fmaxf(dot(d,c.sun),0.f);return v3(.028f,.062f,.14f)*(1-h)+v3(.10f,.135f,.17f)*h+v3(1,.95f,.85f)*(.05f*powf(x,60.f)+.02f*powf(x,8.f));}
__device__ V trace(const G&c,V o,V d,Rng&r){const V E=v3(1,.95f,.87f);V L=v3(0,0,0);const float mg=(1-c.wD)*c.gH+c.wD*c.gD,sim=1-mg;for(int n=0;n<4000;++n){bool df=n>12;float sc=df?sim:1,t=walk(c,o,d,n?60000:120000,r,sc);
  if(t<0){if(d.z<0){V p=o+d*(-o.z/d.z);p.z=.5f;float v=seen(c,p,c.sun,r);V g=(E*(v*c.sun.z/3.14159f)+v3(.05f,.075f,.11f))*v3(.14f,.17f,.095f);if(n==0){float hz=expf(-(-o.z/d.z)/60000);g=g*hz+sky(c,nrm(v3(d.x,d.y,.03f)))*(1-hz);}return L+g;}return L+sky(c,d);}
  if(n==0&&r()>expf(-t/60000))return sky(c,nrm(v3(d.x,d.y,.03f)));
  o=o+d*t;float x=dot(d,c.sun);float lit=seen(c,o,c.sun,r,sc);L=L+E*(lit*(df?1/12.566371f:phase(c,x,n>0)));if(n>200&&r()<.02f)return L;if(df){float q=1-2*r(),ph=6.2831853f*r(),s=sqrtf(fmaxf(0.f,1-q*q));d=v3(s*cosf(ph),s*sinf(ph),q);continue;} // many bounces on: isotropic in thinner cloud, the same diffusion
  float q=pick(c,r),ph=6.2831853f*r(),s=sqrtf(fmaxf(0.f,1-q*q));V u=nrm(crs(fabsf(d.z)<.9f?v3(0,0,1):v3(1,0,0),d)),v=crs(d,u);d=nrm(u*(s*cosf(ph))+v*(s*sinf(ph))+d*q);}return L;}
__global__ void kShoot(G c,float*acc,int W,int Q,V o,V F,V R,V U,float tn,int pass){int x=blockIdx.x*blockDim.x+threadIdx.x,y=blockIdx.y*blockDim.y+threadIdx.y;if(x>=W||y>=Q)return;Rng r{(uint64_t(y)*W+x)*0x9E3779B97F4A7C15ull+uint64_t(pass)*0xD1B54A32D192ED03ull};for(int q=0;q<4;++q)r();V w=nrm(F+R*(((x+r())/W*2-1)*tn)+U*((1-(y+r())/Q*2)*tn*Q/W));V v=trace(c,o,w,r);float*A=acc+3*(size_t(y)*W+x);A[0]+=fminf(v.x,10.f);A[1]+=fminf(v.y,10.f);A[2]+=fminf(v.z,10.f);}
cudaTextureObject_t tex(cudaArray_t a){cudaResourceDesc rd{};rd.resType=cudaResourceTypeArray;rd.res.array.array=a;cudaTextureDesc td{};td.addressMode[0]=td.addressMode[1]=cudaAddressModeWrap;td.addressMode[2]=cudaAddressModeClamp;td.filterMode=cudaFilterModeLinear;td.readMode=cudaReadModeElementType;td.normalizedCoords=1;cudaTextureObject_t t;CK(cudaCreateTextureObject(&t,&rd,&td,nullptr));return t;}
int main(int a,char**v){FILE*f=fopen(v[1],"rb");int h[2];float d[2];CK(fread(h,4,2,f)!=2);CK(fread(d,4,2,f)!=2);G c{};c.N=h[0];c.K=h[1];c.dx=d[0];c.dz=d[1];size_t n=size_t(c.N)*c.N*c.K;std::vector<float> e(n);CK(fread(e.data(),4,n,f)!=n);fclose(f);
 auto env=[](const char*k,float d){auto*s=getenv(k);return s?float(atof(s)):d;};c.raw=env("X",0)>0;c.F=env("R",1);c.detail=env("D",0);c.FN=c.N*c.F;c.FK=c.K*c.F;c.fdx=c.dx/c.F;c.fdz=c.dz/c.F;c.B=8;c.Nb=c.FN/8;c.Kb=(c.FK+7)/8;int W=atoi(v[3]),Q=W*9/16;float budget=atof(v[4]),yaw=atof(v[5]),pit=atof(v[6]),sa=atof(v[7]),se=atof(v[8]),hh=a>9?atof(v[9]):2,cx=a>10?atof(v[10]):0,fov=a>11?atof(v[11]):75;
 cudaChannelFormatDesc cf=cudaCreateChannelDesc<float>(),ch=cudaCreateChannelDescHalf();cudaArray_t A,Bf;CK(cudaMalloc3DArray(&A,&cf,make_cudaExtent(c.N,c.N,c.K)));cudaMemcpy3DParms p{};p.srcPtr=make_cudaPitchedPtr(e.data(),c.N*4,c.N,c.N);p.dstArray=A;p.extent=make_cudaExtent(c.N,c.N,c.K);p.kind=cudaMemcpyHostToDevice;CK(cudaMemcpy3D(&p));c.coarse=tex(A);
 CK(cudaMalloc3DArray(&Bf,&ch,make_cudaExtent(c.FN,c.FN,c.FK)));float*sl;CK(cudaMalloc(&sl,size_t(c.FN)*c.FN*4));void*hs;CK(cudaMalloc(&hs,size_t(c.FN)*c.FN*2));std::vector<float> hsl(size_t(c.FN)*c.FN);std::vector<uint16_t> hh2(hsl.size());dim3 T((c.FN+31)/32,(c.FN+7)/8),B2(32,8);auto t0=std::chrono::steady_clock::now();auto el=[&]{return std::chrono::duration<double>(std::chrono::steady_clock::now()-t0).count();};
 for(int k=0;k<c.FK;++k){kBake<<<T,B2>>>(c,sl,k);CK(cudaMemcpy(hsl.data(),sl,hsl.size()*4,cudaMemcpyDeviceToHost));
#pragma omp parallel for
  for(size_t q=0;q<hsl.size();++q){uint32_t b;memcpy(&b,&hsl[q],4);int e=int(b>>23&255)-112;hh2[q]=e<=0?0:uint16_t((e<<10)|(b>>13&1023));}cudaMemcpy3DParms s{};s.srcPtr=make_cudaPitchedPtr(hh2.data(),c.FN*2,c.FN,c.FN);s.dstArray=Bf;s.dstPos=make_cudaPos(0,0,k);s.extent=make_cudaExtent(c.FN,c.FN,1);s.kind=cudaMemcpyHostToDevice;CK(cudaMemcpy3D(&s));}
 c.fine=tex(Bf);CK(cudaMalloc(&c.maj,size_t(c.Nb)*c.Nb*c.Kb*4));kMaj<<<dim3((c.Nb+7)/8,(c.Nb+7)/8,c.Kb),dim3(8,8)>>>(c);CK(cudaDeviceSynchronize());double bk=el();
 float D=16;c.gH=exp(-.0990567f/(D-1.67154f));c.gD=exp(-2.20679f/(D+3.91029f)-.428934f);c.aD=exp(3.62489f-8.29288f/(D+5.52825f));c.wD=exp(-.599085f/(D-.641583f)-.665888f);c.sun=nrm(v3(cos(se)*cos(sa),cos(se)*sin(sa),sin(se)));V F=v3(cos(pit)*cos(yaw),cos(pit)*sin(yaw),sin(pit)),R=nrm(crs(F,v3(0,0,1))),U=crs(R,F);
 float*acc;size_t m=size_t(W)*Q*3;CK(cudaMalloc(&acc,m*4));CK(cudaMemset(acc,0,m*4));int done=0;t0=std::chrono::steady_clock::now();for(;done<20000&&el()<budget;++done){kShoot<<<dim3((W+7)/8,(Q+7)/8),dim3(8,8)>>>(c,acc,W,Q,v3(cx,env("CY",cx*.6f),hh),F,R,U,tanf(fov*.5f*3.14159f/180),done);CK(cudaDeviceSynchronize());}
 fprintf(stderr,"%s: bake %.1f s, %d samples in %.1f s\n",v[2],bk,done,el());std::vector<float> o(m);CK(cudaMemcpy(o.data(),acc,m*4,cudaMemcpyDeviceToHost));std::vector<uint8_t> im(m);float ex=env("E",1);for(size_t z=0;z<m;++z){float X=o[z]/done*3.6f*ex;X=(X*(2.51f*X+.03f))/(X*(2.43f*X+.59f)+.14f);X=std::clamp(X,0.f,1.f);X=X<=.0031308f?12.92f*X:1.055f*pow(X,1/2.4f)-.055f;im[z]=uint8_t(X*255+.5f);}
 FILE*g=fopen(v[2],"wb");fprintf(g,"P6 %d %d 255\n",W,Q);fwrite(im.data(),1,m,g);fclose(g);}
