// Moist air with ice and precipitation over a thinning atmosphere (anelastic). After Khairoutdinov & Randall 2003:
// prognostic velocity, frozen moist static energy / cp, non-precipitating water, precipitating water; the rest is diagnosed.
// args: case N K dx dz seconds out [restart]; cases: bomex arm dycoms alto storm
// environment: EVERY s writes moments for the engine, OUT.0000.clouds and on, the first after START s (refine.cu); DAMP: see refine.cu, 1 by default
#include "pack.h"
#include <cufft.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <utility>
#include <vector>
#define CK(x) do{auto e_=(x);if(int(e_)){fprintf(stderr,"error %d at line %d\n",int(e_),__LINE__);exit(1);}}while(0)
#define HD __host__ __device__
constexpr float g=9.81f,cp=1004,Lc=2.5e6f,Lf=.334e6f,Rd=287,Rv=461.5f;constexpr int Q=6; // u v w h qt qp
struct G{int N,K;float damp;float dx,dz,Uf,Vf,sh,lh,ust,zs,F0,F1,Nd;float *P,*rho,*rf,*uG,*vG,*sub,*cool,*dry,*mb,*mh,*mq,*T,*qn,*rad;};
struct S{float*f[Q];};
__device__ inline size_t I(const G&c,int i,int j,int k){return (size_t(k)*c.N+(j&(c.N-1)))*c.N+(i&(c.N-1));}
HD inline float cl(float x){return x<0?0:x>1?1:x;}
HD inline float wn(float T){return cl((T-253.16f)/20);} // liquid share of cloud
HD inline float wp(float T){return cl((T-268.16f)/15);} // liquid share of precipitation
HD inline float qs1(float T,float p,float a,float b){float e=610.78f*expf(a*(T-273.16f)/(T-b));return .622f*e/fmaxf(p-.378f*e,e);}
HD inline float qsat(float T,float p){float w=wn(T);return w*qs1(T,p,17.27f,35.86f)+(1-w)*qs1(T,p,21.875f,7.66f);}
HD inline void diag(float h,float qt,float qp,float z,float p,float&T,float&qn){float T0=h-g*z/cp;T=T0;for(int n=0;n<2;++n)T=T0+(Lc+(1-wp(T))*Lf)/cp*qp;qn=0;if(qt<=qsat(T,p))return;
 for(int n=0;n<6;++n){float L=(Lc+(1-wn(T))*Lf)/cp,q=qsat(T,p),F=T-T0-(Lc+(1-wp(T))*Lf)/cp*qp-L*(qt-q);T-=F/(1+L*q*(Lc+(1-wn(T))*Lf)/(Rv*T*T));}qn=fmaxf(0.f,qt-qsat(T,p));}
__device__ inline float weno(float a,float b,float c,float d,float e){float b0=13.f/12*(a-2*b+c)*(a-2*b+c)+.25f*(a-4*b+3*c)*(a-4*b+3*c),b1=13.f/12*(b-2*c+d)*(b-2*c+d)+.25f*(b-d)*(b-d),b2=13.f/12*(c-2*d+e)*(c-2*d+e)+.25f*(3*c-4*d+e)*(3*c-4*d+e),ep=1e-12f*(a*a+b*b+c*c+d*d+e*e)+1e-30f,t=fabsf(b0-b2),r0=t/(b0+ep),r1=t/(b1+ep),r2=t/(b2+ep),w0=.1f*(1+r0*r0),w1=.6f*(1+r1*r1),w2=.3f*(1+r2*r2);return (w0*(2*a-7*b+11*c)+w1*(-b+5*c+2*d)+w2*(2*c+5*d-e))/(6*(w0+w1+w2));}
template<class F>__device__ inline float edge(F&&q,int o,float v){return v>=0?weno(q(o-3),q(o-2),q(o-1),q(o),q(o+1)):weno(q(o+2),q(o+1),q(o),q(o-1),q(o-2));}
#define EACH int i=blockIdx.x*blockDim.x+threadIdx.x,j=blockIdx.y*blockDim.y+threadIdx.y,k=blockIdx.z;if(i>=c.N||j>=c.N)return;size_t x=I(c,i,j,k);
__global__ void kDiag(G c,S s){EACH diag(s.f[3][x],s.f[4][x],s.f[5][x],(k+.5f)*c.dz,c.P[k],c.T[x],c.qn[x]);}
__device__ inline float tv(const G&c,const S&s,size_t x){float n=c.qn[x];return c.T[x]*(1+.61f*(s.f[4][x]-n)-n-s.f[5][x]);}
__global__ void kRad(G c){int i=blockIdx.x*blockDim.x+threadIdx.x,j=blockIdx.y*blockDim.y+threadIdx.y;if(i>=c.N||j>=c.N)return;float tot=0;for(int k=0;k<c.K;++k)tot+=c.rho[k]*c.qn[I(c,i,j,k)]*c.dz;float below=0,F=c.F0*expf(-85*tot)+c.F1;for(int k=0;k<c.K;++k){size_t x=I(c,i,j,k);below+=c.rho[k]*c.qn[x]*c.dz;float n=c.F0*expf(-85*fmaxf(0.f,tot-below))+c.F1*expf(-85*below);c.rad[x]=-(n-F)/(c.rho[k]*cp*c.dz);F=n;}}
__global__ void kRows(G c,S s,double*o){int j=blockIdx.x*blockDim.x+threadIdx.x,k=blockIdx.y;if(j>=c.N)return;double a=0,b=0,q=0;for(int i=0;i<c.N;++i){size_t x=I(c,i,j,k);a+=tv(c,s,x);b+=s.f[3][x];q+=s.f[4][x];}double*r=o+3*(size_t(k)*c.N+j);r[0]=a;r[1]=b;r[2]=q;}
template<class F>__device__ inline float glide(F&&q,int o,float v,float d){float a=q(o-3),b=q(o-2),c=q(o-1),e=q(o),f=q(o+1),h=q(o+2);return (a+h-8*(b+f)+37*(c+e))/60-(v>=0?d:-d)*(h-a+5*(b-f)+10*(e-c))/60;}
template<class A,class B>__device__ inline float flux(const G&c,int k,A&&q,B&&,float ue,float uw,float vn,float vs,float wt,float wb){auto X=[&](int o){return q(o,0,0);};auto Y=[&](int o){return q(0,o,0);};auto Z=[&](int o){return q(0,0,o);};return -(ue*edge(X,1,ue)-uw*edge(X,0,uw)+vn*edge(Y,1,vn)-vs*edge(Y,0,vs))/c.dx-(wt*edge(Z,1,wt)-wb*edge(Z,0,wb))/c.dz;}
template<class A>__device__ inline float gliding(const G&c,A&&q,float ue,float uw,float vn,float vs,float wt,float wb){auto X=[&](int o){return q(o,0,0);};auto Y=[&](int o){return q(0,o,0);};auto Z=[&](int o){return q(0,0,o);};float d=c.damp;return -(ue*glide(X,1,ue,d)-uw*glide(X,0,uw,d)+vn*glide(Y,1,vn,d)-vs*glide(Y,0,vs,d))/c.dx-(wt*glide(Z,1,wt,d)-wb*glide(Z,0,wb,d))/c.dz;}
template<int AX>__device__ float mom(const G&c,const S&s,int i,int j,int k){const float*f=s.f[AX];auto q=[&](int a,int b,int e){int kk=k+e;if(AX==2){if(kk<=0||kk>=c.K)return 0.f;}else kk=kk<0?0:kk>=c.K?c.K-1:kk;return f[I(c,i+a,j+b,kk)];};
 auto A=[&](int h,int a,int b,int e){auto H=[&](int ii,int jj,int kz){if(h==2&&(kz<=0||kz>=c.K))return 0.f;int kc=kz<0?0:kz>=c.K?c.K-1:kz;return s.f[h][I(c,ii,jj,kc)]*(h==2?c.rf[kc]:1.f);};return .5f*(H(i+a,j+b,k+e)+H(i+a-(AX==0),j+b-(AX==1),k+e-(AX==2)));};
 float r=1/(AX==2?c.rf[k]:c.rho[k]);if(c.damp<1)return gliding(c,q,A(0,1,0,0),A(0,0,0,0),A(1,0,1,0),A(1,0,0,0),A(2,0,0,1)*r,A(2,0,0,0)*r);return flux(c,k,q,0,A(0,1,0,0),A(0,0,0,0),A(1,0,1,0),A(1,0,0,0),A(2,0,0,1)*r,A(2,0,0,0)*r);}
__device__ float sca(const G&c,const S&s,const float*f,int i,int j,int k){float b0=f[I(c,i,j,k)];auto q=[&](int a,int b,int e){int kk=k+e;kk=kk<0?0:kk>=c.K?c.K-1:kk;return f[I(c,i+a,j+b,kk)]-b0;};
 float uw=s.f[0][I(c,i,j,k)],ue=s.f[0][I(c,i+1,j,k)],vs=s.f[1][I(c,i,j,k)],vn=s.f[1][I(c,i,j+1,k)],r=1/c.rho[k],wb=k?s.f[2][I(c,i,j,k)]*c.rf[k]*r:0,wt=k+1<c.K?s.f[2][I(c,i,j,k+1)]*c.rf[k+1]*r:0;
 return flux(c,k,q,0,ue,uw,vn,vs,wt,wb)-b0*((ue-uw+vn-vs)/c.dx+(wt-wb)/c.dz);}
__device__ inline float fallP(const G&c,const S&s,int i,int j,int k){if(k>=c.K)return 0;size_t x=I(c,i,j,k);float q=fmaxf(s.f[5][x],0.f);if(q<1e-9f)return 0;float w=wp(c.T[x]),m=c.rho[k]*q,V=w*36.34f*powf(m*1e-3f,.1346f)+(1-w)*2.2f*powf(m*1e3f,.15f);return m*fminf(V*sqrtf(c.rho[0]/c.rho[k]),.6f*c.dz/1.5f);}
__device__ inline float fallI(const G&c,int i,int j,int k){if(k>=c.K)return 0;size_t x=I(c,i,j,k);float m=c.rho[k]*c.qn[x]*(1-wn(c.T[x]));return m<1e-10f?0:m*fminf(8.66f*powf(m,.24f),1.5f);}
__global__ void kRhs(G c,S s,S o){EACH float z=(k+.5f)*c.dz;bool in=k&&k+1<c.K;float gh=in?(c.mh[k+1]-c.mh[k])/c.dz:0,gq=in?(c.mq[k+1]-c.mq[k])/c.dz:0,d=z>c.zs?(z-c.zs)/(c.K*c.dz-c.zs)/200:0,T=c.T[x],qn=c.qn[x],qt=s.f[4][x],qp=fmaxf(s.f[5][x],0.f);
 float a=wn(T),qc=qn*a,qi=qn*(1-a),au=1e-3f*fmaxf(0.f,qc-1e-3f*c.Nd/1e8f)+1e-3f*expf(.025f*(T-273.16f))*fmaxf(0.f,qi-1e-4f),ac=2.2f*powf(qp,.875f)*(qc+.3f*qi),ev=0;if(qn<=0&&qp>1e-8f){float S=1-qt/qsat(T,c.P[k]);ev=fmaxf(0.f,S)*(1.6f+30.39f*powf(c.rho[k]*qp,.2046f)*3.f)*powf(c.rho[k]*qp,.525f)/(2.03e4f+9.58e6f/(c.P[k]*fmaxf(qsat(T,c.P[k]),1e-7f)))/c.rho[k]*10;ev=fminf(ev,qp/10);}
 float pr=fminf(au+ac,qn/10)-ev,r=1/(c.rho[k]*c.dz),dp=(fallP(c,s,i,j,k+1)-fallP(c,s,i,j,k))*r,di=(fallI(c,i,j,k+1)-fallI(c,i,j,k))*r;
 o.f[3][x]=sca(c,s,s.f[3],i,j,k)-c.sub[k]*gh+c.cool[k]+c.rad[x]-(Lc+(1-wp(T))*Lf)/cp*dp-(Lc+Lf)/cp*di+(k==0?c.sh/c.dz:0)-d*(s.f[3][x]-c.mh[k]);
 o.f[4][x]=sca(c,s,s.f[4],i,j,k)-c.sub[k]*gq+c.dry[k]-pr+di+(k==0?c.lh/c.dz:0);o.f[5][x]=sca(c,s,s.f[5],i,j,k)+pr+dp;
 float U=s.f[0][x]+c.Uf,V=s.f[1][x]+c.Vf,dr=k==0?c.ust*c.ust/fmaxf(hypotf(U,V),.5f)/c.dz:0,rl=1.f/7200;
 o.f[0][x]=mom<0>(c,s,i,j,k)-dr*U-(d+rl*.2f)*(U-c.uG[k]);o.f[1][x]=mom<1>(c,s,i,j,k)-dr*V-(d+rl*.2f)*(V-c.vG[k]);
 size_t y=I(c,i,j,k-(k>0));o.f[2][x]=k?mom<2>(c,s,i,j,k)+g*.5f*((tv(c,s,x)-c.mb[k])/c.mb[k]+(tv(c,s,y)-c.mb[k-1])/c.mb[k-1])-d*s.f[2][x]:0;}
__global__ void kStep(G c,S s,S a,S r,float m,float dt){EACH for(int q=0;q<Q;++q){float v=m*a.f[q][x]+(1-m)*(s.f[q][x]+dt*r.f[q][x]);s.f[q][x]=q>=4?fmaxf(v,0.f):v;}}
__global__ void kDiv(G c,S s,float*d){EACH d[x]=c.rho[k]*(s.f[0][I(c,i+1,j,k)]-s.f[0][x]+s.f[1][I(c,i,j+1,k)]-s.f[1][x])/c.dx+((k+1<c.K?c.rf[k+1]*s.f[2][I(c,i,j,k+1)]:0)-(k?c.rf[k]*s.f[2][x]:0))/c.dz;}
__global__ void kTri(G c,cufftComplex*p,float*cc){int i=blockIdx.x*blockDim.x+threadIdx.x,j=blockIdx.y*blockDim.y+threadIdx.y,M=c.N/2+1;if(i>=M||j>=c.N)return;size_t st=size_t(M)*c.N,b0=size_t(j)*M+i;float pi2=6.2831853f/c.N,l=(2*cosf(pi2*i)+2*cosf(pi2*j)-4)/(c.dx*c.dx),v2=1/(c.dz*c.dz);if(!i&&!j)l=-1e-9f;float pc=0;cufftComplex pr{0,0};
 for(int k=0;k<c.K;++k){float a=k?c.rf[k]*v2:0,h=k<c.K-1?c.rf[k+1]*v2:0,m=c.rho[k]*l-a-h-a*pc;pc=h/m;cufftComplex&v=p[b0+k*st];pr.x=(v.x-a*pr.x)/m;pr.y=(v.y-a*pr.y)/m;v=pr;cc[b0+k*st]=pc;}
 for(int k=c.K-2;k>=0;--k){cufftComplex&v=p[b0+k*st];float q=cc[b0+k*st];pr.x=v.x-q*pr.x;pr.y=v.y-q*pr.y;v=pr;}}
__global__ void kGrad(G c,S s,float*p){EACH float n=1.f/(float(c.N)*c.N),h=p[x];s.f[0][x]-=n*(h-p[I(c,i-1,j,k)])/c.dx;s.f[1][x]-=n*(h-p[I(c,i,j-1,k)])/c.dx;if(k)s.f[2][x]-=n*(h-p[I(c,i,j,k-1)])/c.dz;else s.f[2][x]=0;}
__global__ void kMax(G c,S s,float*o){int j=blockIdx.x*blockDim.x+threadIdx.x,k=blockIdx.y;if(j>=c.N)return;float m=0,w=0,t=0,q=0;for(int i=0;i<c.N;++i){size_t x=I(c,i,j,k);m=fmaxf(m,fmaxf(fmaxf(fabsf(s.f[0][x]),fabsf(s.f[1][x]))/c.dx,fabsf(s.f[2][x])/c.dz));w=fmaxf(w,s.f[2][x]);t+=c.qn[x]*c.rho[k]*c.dz;q=fmaxf(q,c.qn[x]);}float*r=o+4*(size_t(k)*c.N+j);r[0]=m;r[1]=w;r[2]=t;r[3]=q;}
// Air without cloud gets the extinction of the water it lacks, below zero (pack.h); rain and snow show from kTrace on.
constexpr float kTrace=4e-5f;
__global__ void kExt(G c,S s,float*o){EACH float q=c.qn[x],T=c.T[x],a=wn(T),rh=c.rho[k],lw=rh*q*a,iw=rh*q*(1-a),pw=rh*s.f[5][x],r=fmaxf(cbrtf(3*lw/(4*3.14159f*1000*c.Nd)),3e-6f);
 float e=1.5f*(lw/(1000*r)+iw/(917*3e-5f));if(q<=0){float full=qsat(T,c.P[k]),lack=fminf((s.f[4][x]-full)/(1+Lc*Lc*full/(cp*Rv*T*T)),0.f);e=1.5f*rh*lack*(a/(1000*6e-6f)+(1-a)/(917*3e-5f));}
 o[x]=fmaxf(e,1.5f*pw/(wp(T)>.5f?1000*5e-4f:500*3e-4f)-kTrace);}
__global__ void kWind(G c,S s,float*o){int n=c.N/4,i=blockIdx.x*blockDim.x+threadIdx.x,j=blockIdx.y*blockDim.y+threadIdx.y,k=blockIdx.z;if(i>=n||j>=n)return;float u=0,v=0,w=0;for(int a=0;a<64;++a){int x=4*i+a%4,y=4*j+a/4%4,z=4*k+a/16;u+=s.f[0][I(c,x,y,z)]+s.f[0][I(c,x+1,y,z)];v+=s.f[1][I(c,x,y,z)]+s.f[1][I(c,x,y+1,z)];w+=s.f[2][I(c,x,y,z)]+(z+1<c.K?s.f[2][I(c,x,y,z+1)]:0);}float*q=o+3*((size_t(k)*n+j)*n+i);q[0]=u/128;q[1]=w/128;q[2]=v/128;}
using Pr=std::vector<std::pair<float,float>>;
float at(const Pr&t,float z){for(size_t i=1;i<t.size();++i)if(z<=t[i].first){float f=(z-t[i-1].first)/(t[i].first-t[i-1].first);return t[i-1].second+f*(t[i].second-t[i-1].second);}return t.back().second;}
template<class T>T*gpu(size_t n){T*p;CK(cudaMalloc(&p,n*sizeof(T)));return p;}
int main(int ac,char**av){std::string cs=av[1];G c{};int N=c.N=atoi(av[2]),K=c.K=atoi(av[3]);c.dx=atof(av[4]);c.dz=atof(av[5]);float secs=atof(av[6]);size_t n=size_t(N)*N*K;float top=K*c.dz;
 c.damp=getenv("DAMP")?atof(getenv("DAMP")):1;const float every=getenv("EVERY")?atof(getenv("EVERY")):0;float shot=getenv("START")?atof(getenv("START")):0;int shots=0;
 c.zs=top*.85f;c.Nd=1.5e8f;std::vector<float> th(K),qt(K),uG(K),vG(K),sub(K),cool(K),dry(K),P(K),rho(K),rf(K+1),mb(K),mh(K),mq(K);float ps=101500,noise=.1f,nz=1600;bool bub=false;
 for(int k=0;k<K;++k){float z=(k+.5f)*c.dz;
  static const float AQ=getenv("MOIST")?atof(getenv("MOIST")):5.2f;static const float FX=getenv("FLUX")?atof(getenv("FLUX")):1,LD=getenv("LID")?atof(getenv("LID")):2500,LK=getenv("LIDK")?atof(getenv("LIDK")):0,AV=getenv("ABOVE")?atof(getenv("ABOVE")):1.5f;
  if(cs=="bomex"){th[k]=at({{0,298.7},{520,298.7},{1480,302.4},{2000,308.2},{3000,311.85}},z);qt[k]=1e-3f*at({{0,17},{520,16.3},{1480,10.7},{2000,4.2},{3000,3}},z);uG[k]=at({{0,-8.75},{700,-8.75},{3000,-4.61}},z);sub[k]=at({{0,0},{1500,-.0065},{2100,0}},z);cool[k]=at({{0,-2},{1500,-2},{3000,0}},z)/86400;dry[k]=at({{0,-1.2e-8},{300,-1.2e-8},{500,0}},z);c.sh=8e-3f;c.lh=5.2e-5f;c.ust=.28f;c.Uf=-6;}
  else if(cs=="arm"){ // Brown et al. 2002, midday fluxes: continental cumulus
   th[k]=at({{0,299},{50,301.5},{350,302.5},{650,303.53},{700,303.7},{1300,307.13},{2500,314},{5500,343.2}},z);qt[k]=1e-3f*at({{0,15.2},{50,15.17},{350,14.98},{650,14.8},{700,14.7},{1300,13.5},{2500,3},{5500,3}},z);uG[k]=5+z*.0008f;c.sh=.12f*FX;c.lh=1.6e-4f*FX;if(getenv("MOIST"))qt[k]+=1e-3f*AQ*at({{0,0},{700,0},{1100,1},{LD,1},{LD+300,0}},z);if(z>LD)th[k]+=LK*std::min(1.f,(z-LD)/200);c.ust=.4f;c.Uf=6;c.Nd=5e8f;ps=97000;}
  else if(cs=="dycoms"){ // Stevens et al. 2005, RF01: stratocumulus under an inversion
   const float D=getenv("LID")?LD:840;th[k]=z<D?289:297.5f+cbrtf(z-D);qt[k]=1e-3f*(z<D?(getenv("MOIST")?AQ:9):AV);uG[k]=7;vG[k]=-5.5f;sub[k]=-3.75e-6f*z;c.sh=15/(1.22f*cp);c.lh=115/(1.22f*Lc);c.ust=.25f;c.Uf=7;c.Vf=-5.5f;c.F0=70;c.F1=22;ps=101780;nz=800;}
  else if(cs=="alto"){ // altocumulus: a thin moist layer 4 km up, turned over by the cooling of its own top, in light shear
   th[k]=at({{0,296},{3500,309},{3650,310},{4250,310},{4300,316},{6500,327}},z);qt[k]=1e-3f*at({{0,8},{3000,3.2},{3600,4.0},{3650,AQ},{4250,AQ},{4300,2.8},{6500,.8}},z);uG[k]=6+.004f*std::max(0.f,z-3000);c.F0=60;c.F1=15;c.Uf=10;c.ust=.1f;c.Nd=1e8f;ps=101000;nz=4250;noise=.15f;}
  else{ // Weisman & Klemp 1982: thunderstorm air, moderate shear
   th[k]=z<12000?300+43*powf(z/12000,1.25f):343*expf(g/(cp*213)*(z-12000));uG[k]=18*tanhf(z/3000);c.Uf=11;c.ust=.2f;c.Nd=5e8f;ps=100000;nz=1500;noise=.2f;bub=true;}}
 float pi=powf(ps/1e5f,Rd/cp),pz=0;for(int k=0;k<K;++k){float z=(k+.5f)*c.dz;pi-=g*(z-pz)/(cp*th[k]*(1+.61f*qt[k]));pz=z;P[k]=1e5f*powf(pi,cp/Rd);float T=th[k]*pi;if(bub){float rh=z<12000?1-.75f*powf(z/12000,1.25f):.25f;qt[k]=std::min(.0145f,rh*qs1(T,P[k],17.27f,35.86f));}rho[k]=P[k]/(Rd*T*(1+.61f*qt[k]));th[k]=T+g*z/cp;}
 rf[0]=rho[0];for(int k=1;k<K;++k)rf[k]=.5f*(rho[k]+rho[k-1]);
 // the published profiles give liquid water potential temperature: above, T is what it would be without condensate, so h is exact
 S s,a,r;for(int q=0;q<Q;++q){s.f[q]=gpu<float>(n);a.f[q]=gpu<float>(n);r.f[q]=gpu<float>(n);}c.T=gpu<float>(n);c.qn=gpu<float>(n);c.rad=gpu<float>(n);CK(cudaMemset(c.rad,0,n*4));size_t M=size_t(N/2+1)*N*K;auto*sp=gpu<cufftComplex>(M);float*cc=r.f[0],*pr=r.f[1];
 std::vector<float> h(n);std::mt19937 rn(1);std::uniform_real_distribution<float> R(-1,1);const int order[Q]={2,0,1,3,4,5};
 if(ac<=8){std::vector<std::array<float,4>> B;for(int b=0;b<(getenv("NB")?atoi(getenv("NB")):6);++b)B.push_back({(R(rn)*.5f+.5f)*N*c.dx,(R(rn)*.5f+.5f)*N*c.dx,1.5f+R(rn),4500+1500*R(rn)});for(int q=0;q<Q;++q){for(int k=0;k<K;++k){float z=(k+.5f)*c.dz;for(int m=0;m<N*N;++m){float v=q==0?uG[k]-c.Uf:q==1?vG[k]-c.Vf:q==3?th[k]+(z<nz?noise*R(rn):0):q==4?qt[k]+(z<nz?noise*2.5e-4f*R(rn):0):0;if(bub&&q==3)for(auto&b:B){float L=N*c.dx,X=std::remainder((m%N)*c.dx-b[0],L),Y=std::remainder((m/N)*c.dx-b[1],L),e=sqrtf((X*X+Y*Y)/(b[3]*b[3])+(z-1400)*(z-1400)/(1400*1400.f));if(e<1)v+=(1.2f+.6f*b[2])*powf(cosf(1.5708f*e),2);}h[size_t(k)*N*N+m]=v;}}CK(cudaMemcpy(s.f[q],h.data(),n*4,cudaMemcpyHostToDevice));}}
 else{FILE*f=fopen(av[8],"rb");int hd[2];float d[2];CK(!f);CK(fread(hd,4,2,f)!=2);CK(fread(d,4,2,f)!=2);int n0=hd[0],k0=hd[1];size_t m=size_t(n0)*n0*k0;std::vector<float> o(m);fseek(f,16+m*4,SEEK_SET);for(int q:order){CK(fread(o.data(),4,m,f)!=m);float sx=float(n0)/N,sz=float(k0)/K;
#pragma omp parallel for
   for(int k=0;k<K;++k)for(int j=0;j<N;++j)for(int i=0;i<N;++i){float X=q==0?i*sx:(i+.5f)*sx-.5f,Y=q==1?j*sx:(j+.5f)*sx-.5f,Z=q==2?k*sz:(k+.5f)*sz-.5f;int A=floorf(X),B=floorf(Y),C=floorf(Z);float t=0;for(int e=0;e<8;++e)t+=(e&1?X-A:1-X+A)*(e&2?Y-B:1-Y+B)*(e&4?Z-C:1-Z+C)*o[(size_t(std::clamp(C+(e>>2),0,k0-1))*n0+((B+((e>>1)&1))&(n0-1)))*n0+((A+(e&1))&(n0-1))];h[(size_t(k)*N+j)*N+i]=t;}
   CK(cudaMemcpy(s.f[q],h.data(),n*4,cudaMemcpyHostToDevice));}fclose(f);}
 auto put=[&](float*&d,std::vector<float>&v){if(!d)d=gpu<float>(v.size());CK(cudaMemcpy(d,v.data(),v.size()*4,cudaMemcpyHostToDevice));};put(c.P,P);put(c.rho,rho);put(c.rf,rf);put(c.uG,uG);put(c.vG,vG);put(c.sub,sub);put(c.cool,cool);put(c.dry,dry);
 int dim[2]={N,N},bt=0;for(int b:{50,48,40,32,25,20})if(K%b==0){bt=b;break;}if(!bt||bt>K){fprintf(stderr,"K must divide by 20..50\n");return 1;}cufftHandle f1,f2;size_t w1,w2;CK(cufftCreate(&f1));CK(cufftCreate(&f2));CK(cufftSetAutoAllocation(f1,0));CK(cufftSetAutoAllocation(f2,0));CK(cufftMakePlanMany(f1,2,dim,0,1,0,0,1,0,CUFFT_R2C,bt,&w1));CK(cufftMakePlanMany(f2,2,dim,0,1,0,0,1,0,CUFFT_C2R,bt,&w2));void*wk=gpu<char>(std::max(w1,w2));CK(cufftSetWorkArea(f1,wk));CK(cufftSetWorkArea(f2,wk));
 dim3 B(32,8),D((N+31)/32,(N+7)/8,K),D1((N+31)/32,(N+7)/8),Dt((N/2+1+31)/32,(N+7)/8),Br(64),Dr((N+63)/64,K);double*rows=gpu<double>(3*size_t(N)*K);std::vector<double> hr(3*size_t(N)*K);float*mx=gpu<float>(4*size_t(N)*K);std::vector<float> hm(4*size_t(N)*K);
 auto project=[&]{kDiv<<<D,B>>>(c,s,pr);size_t pl=size_t(N)*N,ph=size_t(N/2+1)*N;for(int k=0;k<K;k+=bt)CK(cufftExecR2C(f1,pr+k*pl,sp+k*ph));kTri<<<Dt,B>>>(c,sp,cc);for(int k=0;k<K;k+=bt)CK(cufftExecC2R(f2,sp+k*ph,pr+k*pl));kGrad<<<D,B>>>(c,s,pr);};
 auto T0=std::chrono::steady_clock::now();double t=0,rep=0;int step=0;project();kDiag<<<D,B>>>(c,s);
 while(t<secs){kMax<<<Dr,Br>>>(c,s,mx);CK(cudaMemcpy(hm.data(),mx,hm.size()*4,cudaMemcpyDeviceToHost));float m=0,w=0,wat=0;int ht=0,lo=K;for(int k=0;k<K;++k){float q=0;for(int j=0;j<N;++j){float*v=&hm[4*(size_t(k)*N+j)];m=std::max(m,v[0]);w=std::max(w,v[1]);wat+=v[2];q=std::max(q,v[3]);}if(q>1e-5f){ht=k;lo=std::min(lo,k);}}if(!(m<1e3f)){printf("blew up at %g\n",t);return 1;}float dt=std::min({.12f*c.dx,6.f,.7f/m});
  if(t>=rep){rep+=secs/8;printf("%s t %5.0f step %d dt %.2f cloud %.0f-%.0f m water %.1f g/m2 wmax %.1f wall %.0f s\n",cs.c_str(),t,step,dt,lo<K?(lo+.5f)*c.dz:0,ht*c.dz,wat/(N*N)*1000,w,std::chrono::duration<double>(std::chrono::steady_clock::now()-T0).count());fflush(stdout);}
  if(every>0&&t>=shot){shot+=every;clouds::Wind wd{N/4,K/4,4*c.dx,4*c.dz,{}};wd.v.resize(3*size_t(N/4)*(N/4)*(K/4));kWind<<<dim3((N/4+31)/32,(N/4+7)/8,K/4),B>>>(c,s,r.f[0]);CK(cudaMemcpy(wd.v.data(),r.f[0],wd.v.size()*4,cudaMemcpyDeviceToHost));kDiag<<<D,B>>>(c,s);kExt<<<D,B>>>(c,s,r.f[0]);CK(cudaMemcpy(h.data(),r.f[0],n*4,cudaMemcpyDeviceToHost));char nm[32];snprintf(nm,32,".%04d.clouds",shots++);clouds::pack(std::string(av[7])+nm,h.data(),N,K,c.dx,c.dz,0,wd,float(t),0);fflush(stdout);}
  for(int q=0;q<Q;++q)CK(cudaMemcpy(a.f[q],s.f[q],n*4,cudaMemcpyDeviceToDevice));const float A[3]={0,.75f,1.f/3};
  for(int st=0;st<3;++st){kDiag<<<D,B>>>(c,s);if(c.F0>0)kRad<<<D1,B>>>(c);kRows<<<Dr,Br>>>(c,s,rows);{ // needs mb only on the host
    CK(cudaMemcpy(hr.data(),rows,hr.size()*8,cudaMemcpyDeviceToHost));}for(int k=0;k<K;++k){double e[3]={0,0,0};for(int j=0;j<N;++j)for(int q=0;q<3;++q)e[q]+=hr[3*(size_t(k)*N+j)+q];double v=1./(double(N)*N);mb[k]=e[0]*v;mh[k]=e[1]*v;mq[k]=e[2]*v;}put(c.mb,mb);put(c.mh,mh);put(c.mq,mq);kRhs<<<D,B>>>(c,s,r);kStep<<<D,B>>>(c,s,a,r,A[st],dt);project();}
  t+=dt;++step;CK(cudaGetLastError());}
 kDiag<<<D,B>>>(c,s);kExt<<<D,B>>>(c,s,r.f[0]);FILE*f=fopen(av[7],"wb");int hd[2]={N,K};float d[2]={c.dx,c.dz};fwrite(hd,4,2,f);fwrite(d,4,2,f);auto out=[&](float*p){CK(cudaMemcpy(h.data(),p,n*4,cudaMemcpyDeviceToHost));fwrite(h.data(),4,n,f);};out(r.f[0]);for(int q:order)out(s.f[q]);fclose(f);int cov=0;CK(cudaMemcpy(h.data(),r.f[0],n*4,cudaMemcpyDeviceToHost));for(int q=0;q<N*N;++q){float o=0;for(int k=0;k<K;++k)o+=std::max(h[size_t(k)*N*N+q],0.f)*c.dz;cov+=o>.3f;}printf("%s end t %.0f steps %d cover %.3f wall %.0f s\n",cs.c_str(),t,step,float(cov)/(N*N),std::chrono::duration<double>(std::chrono::steady_clock::now()-T0).count());}
