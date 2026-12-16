precision highp float;
uniform float sec;
uniform int layers;
const float TAU=6.2831853;
vec3 palette(float v){return .51+.49*cos(TAU*(v+vec3(.02,.34,.58)));}
void main(){
 vec2 p=(gl_FragCoord.xy-vec2(600.,1000.))/600.;
 float t=sec*.55;
 p-=.13*vec2(sin(t*.87),cos(t*.72));
 float r=max(length(p),.012),a=atan(p.y,p.x)/TAU;
 float z=1./r; float fog=exp(-.105*z);
 vec3 col=vec3(.007,.015,.042)+vec3(.14,.28,.36)*exp(-r*6.);
 for(int j=0;j<12;j++){
  if(j>=layers)break;
  float i=float(j),phase=i*2.39996;
  float depth=z*(1.+.07*i)+t*(2.+.11*i)+phase;
  float twist=sin(depth*.58+phase+t)*.084+.024*depth;
  vec2 uv=vec2((a+twist)*12.+i*.5,depth*.8);
  vec2 q=abs(fract(uv)-.5);
  float rail=abs(q.x-.32)*2.;
  float gate=abs(q.y-.4)+max(q.x-.34,0.);
  float light=.001/(.004+rail*rail*12.)+.002/(.005+gate*gate*24.);
  float streak=exp(-16.*q.x-4.*q.y)*(.6+.4*cos(phase+depth));
  col+=fog*palette(.076*depth+i*.113-t*.1)*(light+streak)*(.8/(1.+.18*i));
 }
 col=1.-exp(-col*1.6);
 gl_FragColor=vec4(pow(col,vec3(.8)),1.);
}
