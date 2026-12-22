# aim.py file distance azimuth-deg : camera x, y and yaw that look at the tallest cloud from that side
import sys,numpy as np
f=open(sys.argv[1],'rb');N,K=np.fromfile(f,np.int32,2);dx,dz=np.fromfile(f,np.float32,2);e=np.fromfile(f,np.float32,N*N*K).reshape(K,N,N)
z=(np.arange(K)+.5)[:,None,None]*dz;s=(e*z*z).sum(0);F=np.fft.fft2(s);k=np.exp(-.5*((np.fft.fftfreq(N)*N/8)**2));s=np.fft.ifft2(F*k[:,None]*k[None]).real
j,i=np.unravel_index(s.argmax(),s.shape);d=float(sys.argv[2]);a=np.radians(float(sys.argv[3]))
print("%.0f %.0f %.4f"%(i*dx-d*np.cos(a),j*dx-d*np.sin(a),a),file=sys.stdout)
c=e>1e-3;print("cover",(( e.sum(0)*dz)>.3).mean(),"top",np.where(c.any((1,2)))[0][-1]*dz,"max ext",e.max(),file=sys.stderr)
