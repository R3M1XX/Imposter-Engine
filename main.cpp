// Impostor engine (raylib 5.5, OpenGL 3.3). Needs tree.glb next to the exe.
#include "raylib.h"
#include "raymath.h"
#include "rlgl.h"
#include <cmath>
#include <vector>
#include <algorithm>
using GenQueriesFn=void(*)(int,unsigned int*);
using BeginQueryFn=void(*)(unsigned int,unsigned int);
using EndQueryFn=void(*)(unsigned int);
using GetQueryivFn=void(*)(unsigned int,unsigned int,int*);
using GetQueryui64vFn=void(*)(unsigned int,unsigned int,unsigned long long*);

const int RES = 512, GRASS_RES = 276, YAWS = 32, PITCHES = 19;   // 11.25 x 10 degree steps, pitch -90..+90
const float WORLD = 1024, STEP = 4, TREE_H = 12;

// ---------- Perlin noise ----------
static float grad(int x, int y, float dx, float dy) {
    unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    float a = (h ^ (h >> 16)) * (2 * PI / 4294967296.0f);
    return cosf(a) * dx + sinf(a) * dy;
}
static float perlin(float x, float y) {
    int X = (int)floorf(x), Y = (int)floorf(y);
    float fx = x - X, fy = y - Y;
    auto fade = [](float t) { return t * t * t * (t * (t * 6 - 15) + 10); };
    float a = Lerp(grad(X, Y, fx, fy), grad(X + 1, Y, fx - 1, fy), fade(fx));
    float b = Lerp(grad(X, Y + 1, fx, fy - 1), grad(X + 1, Y + 1, fx - 1, fy - 1), fade(fx));
    return Lerp(a, b, fade(fy));
}
static float fbm(float x, float y) {
    float s = 0, a = 1;
    for (int i = 0; i < 4; i++, a *= 0.5f, x *= 2, y *= 2) s += a * perlin(x, y);
    return s;
}
static float ground(float x, float z) { return fbm(x / 450, z / 450) * 55; }

// ---------- Shaders ----------
const char* MESH_VS = R"(#version 330
in vec3 vertexPosition; in vec2 vertexTexCoord; in vec3 vertexNormal; in vec4 vertexColor;
uniform mat4 mvp; out vec2 uv; out vec3 n; out vec4 col; out vec3 wp;
void main(){ uv=vertexTexCoord; n=vertexNormal; col=vertexColor; wp=vertexPosition;
  gl_Position=mvp*vec4(vertexPosition,1.0); })";

const char* CAPTURE_FS = R"(#version 330
in vec2 uv; in vec3 n; in vec4 col; in vec3 wp; out vec4 o;
uniform sampler2D texture0, shadowMap; uniform vec4 colDiffuse; uniform mat4 lightVP; uniform int useShadow, isGrass; uniform vec3 sunDir; uniform vec2 span;
float sunlit(){
  vec4 p=lightVP*vec4(wp,1.0); vec3 s=p.xyz/p.w*0.5+0.5;
  vec2 t=1.0/vec2(textureSize(shadowMap,0)); float sum=0.0;
  for(int x=-2;x<=2;x++) for(int y=-2;y<=2;y++)
    sum+=(s.z-0.003 <= texture(shadowMap,s.xy+vec2(x,y)*t).r) ? 1.0 : 0.0;
  return sum/25.0; }
void main(){ vec4 c=texture(texture0,uv)*colDiffuse*col; if(c.a<0.4) discard;
  float diff=0.7;
  if(dot(n,n)>0.01) diff=abs(dot(normalize(n),sunDir));
  float l=1.0;
  if(useShadow==1) l=0.42+(0.35+0.5*diff)*sunlit();
  if(isGrass==1 && useShadow==1)          // soft shadows, slightly darker roots
    l=(0.38+(0.25+0.3*diff)*sunlit())*mix(0.8,1.0,smoothstep(span.x,mix(span.x,span.y,0.8),wp.y))*0.82;
  if(isGrass==0) {
    float lum=dot(c.rgb,vec3(0.299,0.587,0.114));
    c.rgb=mix(vec3(lum),c.rgb,0.75);
    c.rgb*=vec3(1.08,1.02,0.82);
  }
  if(isGrass==1) {
    c.rgb *= vec3(1.12, 1.0, 0.80);
    c.rgb = mix(c.rgb, vec3(0.36, 0.25, 0.10), 0.07);
  }
  o=vec4(c.rgb*l,1.0); })";

const char* GROUND_FS = R"(#version 330
#extension GL_ARB_texture_gather : enable
in vec3 n; in vec3 wp;
uniform vec3 cam;
uniform sampler2D shadowTex, grassAtlas;
uniform float grassTileSize, time;
out vec4 o;
const vec3 SUN=normalize(vec3(0.4,0.8,0.3));
float cloudHash(ivec2 p){
  uint h=uint(p.x)*374761393u+uint(p.y)*668265263u;
  h=(h^(h>>13))*1274126177u; h^=h>>16; return float(h&65535u)/65535.0;
}
float cloudValue(vec2 p){
  ivec2 i=ivec2(floor(p)); vec2 f=fract(p); f=f*f*(3.0-2.0*f);
  return mix(mix(cloudHash(i),cloudHash(i+ivec2(1,0)),f.x),
             mix(cloudHash(i+ivec2(0,1)),cloudHash(i+ivec2(1,1)),f.x),f.y);
}
float cloudShadow(vec3 wp,float time){
  vec2 p=(wp.xz+(SUN.xz/SUN.y)*(1100.0-wp.y)-time*vec2(24.0,6.9))/900.0;
  float n=0.60*cloudValue(p)+0.28*cloudValue(p*2.0+vec2(7,3))+0.12*cloudValue(p*4.0+vec2(11,19));
  const float CLOUD_SHADOW_STRENGTH=0.22;
  return 1.0-CLOUD_SHADOW_STRENGTH*smoothstep(0.42,0.72,n);
}
float shade(vec3 p,float ref){
  vec2 q=(p.xz-SUN.xz/SUN.y*p.y)/1120.0+0.5;
  vec2 texel=1.0/vec2(textureSize(shadowTex,0));
  float s=0.0,total=0.0;
#if defined(GL_ARB_texture_gather)
  vec2 base=(floor(q/texel)+0.5)*texel;
  const ivec2 offsets[4]=ivec2[4](ivec2(0,0),ivec2(7,0),ivec2(0,7),ivec2(7,7));
  for(int y=-3;y<=3;y+=2) for(int x=-3;x<=3;x+=2){
    vec4 raw=textureGatherOffsets(shadowTex,base+vec2(x,y)*texel*7.0,offsets,0);
    for(int j=0;j<2;j++) for(int i=0;i<2;i++){
      int tx=x+i, ty=y+j;
      if(tx>3 || ty>3) continue;
      float w=exp(-0.22*float(tx*tx+ty*ty));
      float depth=1000.0-2000.0*raw[i+2*j];
      s+=w*smoothstep(ref-0.8,ref+0.8,depth); total+=w;
    }
  }
#else
  for(int y=-3;y<=3;y++) for(int x=-3;x<=3;x++){
    float w=exp(-0.22*float(x*x+y*y));
    float depth=1000.0-2000.0*texture(shadowTex,q+vec2(x,y)*texel*7.0).r;
    s+=w*smoothstep(ref-0.8,ref+0.8,depth); total+=w;
  }
#endif
  return s/total;
}vec3 tileHash(vec2 p){
  vec3 q=fract(vec3(p.xyx)*vec3(0.1031,0.1030,0.0973));
  q+=dot(q,q.yxz+33.33); return fract((q.xxy+q.yxx)*q.zyx);
}
vec4 grassTile(vec2 p,vec2 cell,float tileSize,float lod){
  vec3 rnd=tileHash(cell);
  vec2 center=(cell+0.5+(rnd.xy-0.5)*0.16)*tileSize*0.40;
  vec2 local=(p-center)/tileSize;
  float window=1.0-smoothstep(0.32,0.49,length(local));
  if(window<=0.0) return vec4(0.0);
  float angle=rnd.z*6.2831853;
  mat2 rot=mat2(cos(angle),sin(angle),-sin(angle),cos(angle));
  vec2 uv=rot*local+0.5;
  if(any(lessThan(uv,vec2(0.0))) || any(greaterThan(uv,vec2(1.0)))) return vec4(0.0);
  // Pitch 18 is the straight-down view in the grass atlas.
  vec2 atlasUV=(vec2(0.0,18.0)+clamp(uv,0.008,0.992))/vec2(32.0,19.0);
  return textureLod(grassAtlas,atlasUV,lod)*window;
}
float terrainNoise(vec2 p){
  vec2 i=floor(p), f=fract(p); f=f*f*(3.0-2.0*f);
  return mix(mix(tileHash(i).x,tileHash(i+vec2(1,0)).x,f.x),
             mix(tileHash(i+vec2(0,1)).x,tileHash(i+vec2(1,1)).x,f.x),f.y);
}void main(){
  // LOGDEPTH-OFF: gl_FragDepth=log2(1.0+1.0/gl_FragCoord.w)/log2(3001.0);
  float d=distance(cam,wp);
  float tileSize=max(grassTileSize,0.01);
  float footprint=max(length(dFdx(wp.xz)),length(dFdy(wp.xz)));
  float lod=clamp(log2(max(footprint*276.0/tileSize,1.0)),0.0,5.0);
  vec2 cell=floor(wp.xz/(tileSize*0.40)-0.5);
  vec4 tex=vec4(0.0);
  for(int y=0;y<=1;y++) for(int x=0;x<=1;x++)
    tex+=grassTile(wp.xz,cell+vec2(x,y),tileSize,lod);
  // The atlas has transparent spaces between blades. Fill those with a
  // subdued, grass-colored base and fade subpixel detail in the distance.
  vec3 base=vec3(0.15,0.23,0.055);
  vec3 blades=tex.rgb/max(tex.a,0.0001);
  float cover=smoothstep(0.015,0.55,tex.a);
  vec3 c=mix(base,blades,cover);
  const float dryPatchStrength=0.45;
  float dryNoise=0.70*terrainNoise(wp.xz*0.008)+0.30*terrainNoise(wp.xz*0.03);
  float dry=smoothstep(0.43,0.72,dryNoise)*dryPatchStrength;
  c=mix(c,vec3(0.38,0.34,0.14),dry);
  float distant=smoothstep(tileSize/24.0,tileSize/5.0,footprint);
  c=mix(c,vec3(0.23,0.31,0.085),distant*0.85);
  const float slopeDirtStrength=0.55;
  float slope=1.0-smoothstep(0.75,0.92,normalize(n).y);
  c=mix(c,vec3(0.30,0.26,0.20),slope*slopeDirtStrength);
  float canopy=shade(wp,dot(wp,SUN)+0.25);
  const float canopySoilStrength=0.60;
  c=mix(c,vec3(0.16,0.12,0.07),canopy*canopySoilStrength);
  c*=0.45+0.65*max(dot(normalize(n),SUN),0.0);
  c*=1.0-0.55*canopy;
  c*=cloudShadow(wp,time);
  o=vec4(mix(c,vec3(0.62,0.75,0.88),1.0-exp(-d*d/310000.0)),1.0);
})";
// The quad faces the camera. The 4 surrounding captured views are reprojected onto it and blended.
const char* TREE_VS = R"(#version 330
layout(location=0) in vec4 inst;            // base position, scale
uniform mat4 mvp; uniform vec3 cam; uniform float radius, centerH, turn, maxDist, nearDist; uniform vec2 grid;
out vec2 uv0, uv1, uv2, uv3; flat out vec2 tile0, tile1, blend; flat out float bright; flat out float centerD; flat out float sway, baseV, nearFade; uniform float time; uniform float vary; uniform int shadowPass; out vec3 wp;
const vec3 SUN=normalize(vec3(0.4,0.8,0.3));
const float PI=3.14159265;
vec3 rotY(vec3 v,float a){ return vec3(v.x*cos(a)+v.z*sin(a), v.y, -v.x*sin(a)+v.z*cos(a)); }
vec2 project(vec3 off,float xi,float yi){
  float y=xi*2.0*PI/grid.x, p=yi*PI/(grid.y-1.0)-PI*0.5;
  vec3 dir=vec3(cos(p)*sin(y),sin(p),cos(p)*cos(y));
  vec3 r=vec3(cos(y),0,-sin(y)); vec3 u=cross(dir,r);
  return vec2(dot(off,r),dot(off,u))*0.5+0.5; }
float groveHash(vec2 p){
  vec3 q=fract(vec3(p.xyx)*0.1031);
  q+=dot(q,q.yzx+33.33); return fract((q.x+q.y)*q.z);
}
float groveNoise(vec2 p){
  vec2 i=floor(p), f=fract(p); f=f*f*(3.0-2.0*f);
  return mix(mix(groveHash(i),groveHash(i+vec2(1,0)),f.x),
             mix(groveHash(i+vec2(0,1)),groveHash(i+vec2(1,1)),f.x),f.y);
}
void main(){
  vec2 q[6]=vec2[](vec2(-1,-1),vec2(1,-1),vec2(1,1),vec2(-1,-1),vec2(1,1),vec2(-1,1));
  vec2 k=q[gl_VertexID];
  uint hx=uint(int(floor(inst.x*2.0))+2048);
  uint hz=uint(int(floor(inst.z*2.0))+2048);
  uint hh=hx*374761393u+hz*668265263u;
  hh=(hh^(hh>>13))*1274126177u; hh^=hh>>16;
  float yStretch=(vary==0.0) ? mix(0.93,1.07,float(hh&1023u)/1023.0) : 1.0;
  vec3 c=inst.xyz+vec3(0,centerH*inst.w*yStretch,0);
  vec3 d=rotY(shadowPass==1 ? SUN : normalize(cam-c),-turn);
  float y=atan(d.x,d.z);
  vec3 right=vec3(cos(y),0,-sin(y)); vec3 up=cross(d,right);
  float rand=fract(sin(dot(mod(inst.xz,97.0),vec2(41.17,289.53)))*24634.6345);
  bright=1.0+(rand-0.5)*vary;
  if(vary==0.0){
    float grove=0.70*groveNoise(inst.xz/75.0+vec2(13,7))
               +0.30*groveNoise(inst.xz/32.0+vec2(4,19));
    bright*=1.0-0.35*smoothstep(0.43,0.72,grove);
  }               // each clump a little lighter or darker
  vec3 off=right*k.x+up*k.y;                 // tree-local, in units of radius
  float fx=mod(y/(2.0*PI)*grid.x,grid.x);
  float fy=clamp((asin(clamp(d.y,-1.0,1.0))+PI*0.5)/PI*(grid.y-1.0),0.0,grid.y-1.0);
  float x0=floor(fx), y0=min(floor(fy),grid.y-2.0), x1=mod(x0+1.0,grid.x);
  tile0=vec2(x0,y0); tile1=vec2(x1,y0+1.0); blend=vec2(fx-x0,fy-y0);
  uv0=project(off,x0,y0); uv1=project(off,x1,y0);
  uv2=project(off,x0,y0+1.0); uv3=project(off,x1,y0+1.0);
  float camDist=distance(cam,c);
  float fade=1.0-smoothstep(maxDist*0.55,maxDist,camDist);
  if(shadowPass==1) fade=1.0;   // shrink away far off
  vec3 worldOff=rotY(off,turn)*radius*inst.w*fade;
  worldOff.y*=yStretch;
  wp=mix(inst.xyz,c,fade)+worldOff;
  centerD=dot(c,SUN);
  sway=0.0; baseV=0.5-0.5*centerH/radius;      // wind: rolling gusts plus a little flutter
  if(vary>0.0 && shadowPass!=1){
    float gust=0.6+0.4*sin(dot(inst.xz,vec2(0.031,-0.047))-time*0.7);
    sway=(0.09*sin(dot(inst.xz,vec2(0.16,0.11))-time*2.0)+0.025*sin(time*5.0+rand*6.283))*gust;
  }
  gl_Position=mvp*vec4(wp,1.0);
  nearFade=smoothstep(nearDist*0.75,nearDist*1.25,camDist);
  if(shadowPass==1) gl_Position=vec4((wp.xz-SUN.xz/SUN.y*wp.y)/560.0,-centerD/1000.0,1.0);
  else if(nearFade<=0.0) gl_Position=vec4(2.0,2.0,2.0,1.0); })";

const char* TREE_FS = R"(#version 330
#extension GL_ARB_texture_gather : enable
in vec2 uv0, uv1, uv2, uv3; flat in vec2 tile0, tile1, blend; flat in float bright; flat in float centerD; flat in float sway, baseV, nearFade; in vec3 wp;
uniform sampler2D shadowTex; uniform float vary, time; uniform int shadowPass;
const vec3 SUN=normalize(vec3(0.4,0.8,0.3));
float cloudHash(ivec2 p){
  uint h=uint(p.x)*374761393u+uint(p.y)*668265263u;
  h=(h^(h>>13))*1274126177u; h^=h>>16; return float(h&65535u)/65535.0;
}
float cloudValue(vec2 p){
  ivec2 i=ivec2(floor(p)); vec2 f=fract(p); f=f*f*(3.0-2.0*f);
  return mix(mix(cloudHash(i),cloudHash(i+ivec2(1,0)),f.x),
             mix(cloudHash(i+ivec2(0,1)),cloudHash(i+ivec2(1,1)),f.x),f.y);
}
float cloudShadow(vec3 wp,float time){
  vec2 p=(wp.xz+(SUN.xz/SUN.y)*(1100.0-wp.y)-time*vec2(24.0,6.9))/900.0;
  float n=0.60*cloudValue(p)+0.28*cloudValue(p*2.0+vec2(7,3))+0.12*cloudValue(p*4.0+vec2(11,19));
  const float CLOUD_SHADOW_STRENGTH=0.22;
  return 1.0-CLOUD_SHADOW_STRENGTH*smoothstep(0.42,0.72,n);
}
float shade(vec3 p,float ref){
  vec2 q=(p.xz-SUN.xz/SUN.y*p.y)/1120.0+0.5;
#if defined(GL_ARB_texture_gather)
  vec4 d=1000.0-2000.0*textureGather(shadowTex,q,0);
  return dot(step(vec4(ref),d),vec4(0.25));
#else
  vec2 t=vec2(0.6/8192.0,-0.6/8192.0); float s=0.0;
  s+=step(ref,1000.0-2000.0*texture(shadowTex,q+t.xx).r); s+=step(ref,1000.0-2000.0*texture(shadowTex,q+t.xy).r);
  s+=step(ref,1000.0-2000.0*texture(shadowTex,q+t.yx).r); s+=step(ref,1000.0-2000.0*texture(shadowTex,q+t.yy).r);
  return s*0.25;
#endif
}
uniform sampler2D atlas; uniform vec3 cam; uniform vec2 grid; uniform float cutoff; out vec4 o;
vec4 view(vec2 uv,vec2 tile){
  float h=clamp((uv.y-baseV)/(1.0-baseV),0.0,1.0);
  uv.x-=sway*h*h;                            // roots stay put, tips bend the most
  vec4 c=texture(atlas,(tile+clamp(uv,0.002,0.998))/grid);
  vec2 in2=step(vec2(0.0),uv)*step(uv,vec2(1.0));
  return c*in2.x*in2.y; }
void main(){
  // LOGDEPTH-OFF: gl_FragDepth=shadowPass==1 ? gl_FragCoord.z : log2(1.0+1.0/gl_FragCoord.w)/log2(3001.0);
  vec4 a=mix(view(uv0,tile0), view(uv1,vec2(tile1.x,tile0.y)), blend.x);
  vec4 b=mix(view(uv2,vec2(tile0.x,tile1.y)), view(uv3,tile1), blend.x);
  vec4 c=mix(a,b,blend.y);
  if(c.a<cutoff) discard;
  if(shadowPass==1){ o=vec4(1.0); return; }
  float pattern=fract(52.9829189*fract(dot(gl_FragCoord.xy,vec2(0.06711056,0.00583715))));
  if(pattern>=nearFade) discard;
  if(shadowPass==2){ o=vec4(1.0); return; }
  // Each plant only takes shade from plants nearer the sun than itself
  float lit=1.0-(vary>0.0 ? 0.4 : 0.5)*shade(wp,centerD+(vary>0.0 ? 0.3 : 1.0));
  float d=distance(cam,wp);
  vec3 shaded=c.rgb/c.a*bright*lit*cloudShadow(wp,time);
  if(vary>0.0){
    const float WIND_WAVE_STRENGTH=0.065;
    const float WIND_BREAKUP_STRENGTH=0.015;
    float windWave=sin(dot(wp.xz,vec2(0.031,-0.047))-time*0.7);
    float windBreakup=sin(dot(wp.xz,vec2(-0.09,0.06))-time*1.3);
    shaded*=1.0+WIND_WAVE_STRENGTH*windWave+WIND_BREAKUP_STRENGTH*windBreakup;
  }
  o=vec4(mix(shaded,vec3(0.62,0.75,0.88),1.0-exp(-d*d/310000.0)),1.0); })";

const char* NEAR_VS = R"(#version 330
in vec3 vertexPosition, vertexNormal; in vec2 vertexTexCoord; in vec4 vertexColor;
uniform mat4 mvp, matModel, matNormal, localLightVP;
out vec2 uv; out vec3 normal, world; out vec4 color, lightClip; out float localY;
void main(){
  uv=vertexTexCoord; color=vertexColor;
  world=(matModel*vec4(vertexPosition,1.0)).xyz;
  normal=normalize(mat3(matNormal)*vertexNormal);
  localY=vertexPosition.y;
  lightClip=localLightVP*vec4(vertexPosition,1.0);
  gl_Position=mvp*vec4(vertexPosition,1.0);
})";
const char* NEAR_FS = R"(#version 330
#extension GL_ARB_texture_gather : enable
in vec2 uv; in vec3 normal, world; in vec4 color, lightClip; in float localY;
uniform sampler2D texture0; uniform vec4 colDiffuse;
uniform vec3 cam; uniform vec2 span; uniform int isGrass;
uniform float farWeight, casterDepth, time;
uniform sampler2D shadowTex, selfShadow;
float selfVisibility(float diff){
  vec3 p=lightClip.xyz/lightClip.w*0.5+0.5;
  if(any(lessThan(p.xy,vec2(0.0))) || any(greaterThan(p.xy,vec2(1.0)))) return 1.0;
  float bias=max(0.0012,0.003*(1.0-diff)), s=0.0;
  vec2 texel=1.0/vec2(textureSize(selfShadow,0));
  for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++)
    s+=step(p.z-bias,texture(selfShadow,p.xy+vec2(x,y)*texel).r);
  return s/9.0;
}
const vec3 SUN=normalize(vec3(0.4,0.8,0.3));
float cloudHash(ivec2 p){
  uint h=uint(p.x)*374761393u+uint(p.y)*668265263u;
  h=(h^(h>>13))*1274126177u; h^=h>>16; return float(h&65535u)/65535.0;
}
float cloudValue(vec2 p){
  ivec2 i=ivec2(floor(p)); vec2 f=fract(p); f=f*f*(3.0-2.0*f);
  return mix(mix(cloudHash(i),cloudHash(i+ivec2(1,0)),f.x),
             mix(cloudHash(i+ivec2(0,1)),cloudHash(i+ivec2(1,1)),f.x),f.y);
}
float cloudShadow(vec3 wp,float time){
  vec2 p=(wp.xz+(SUN.xz/SUN.y)*(1100.0-wp.y)-time*vec2(24.0,6.9))/900.0;
  float n=0.60*cloudValue(p)+0.28*cloudValue(p*2.0+vec2(7,3))+0.12*cloudValue(p*4.0+vec2(11,19));
  const float CLOUD_SHADOW_STRENGTH=0.22;
  return 1.0-CLOUD_SHADOW_STRENGTH*smoothstep(0.42,0.72,n);
}
float sceneShade(vec3 p,float ref){
  vec2 q=(p.xz-SUN.xz/SUN.y*p.y)/1120.0+0.5;
#if defined(GL_ARB_texture_gather)
  vec4 d=1000.0-2000.0*textureGather(shadowTex,q,0);
  return dot(step(vec4(ref),d),vec4(0.25));
#else
  vec2 t=vec2(0.6/8192.0,-0.6/8192.0); float s=0.0;
  s+=step(ref,1000.0-2000.0*texture(shadowTex,q+t.xx).r);
  s+=step(ref,1000.0-2000.0*texture(shadowTex,q+t.xy).r);
  s+=step(ref,1000.0-2000.0*texture(shadowTex,q+t.yx).r);
  s+=step(ref,1000.0-2000.0*texture(shadowTex,q+t.yy).r);
  return s*0.25;
#endif
}
out vec4 o;
void main(){
  float pattern=fract(52.9829189*fract(dot(gl_FragCoord.xy,vec2(0.06711056,0.00583715))));
  if(pattern<farWeight) discard;
  vec4 c=texture(texture0,uv)*colDiffuse*color;
  if(c.a<0.4) discard;
  float diff=abs(dot(normalize(normal),normalize(vec3(0.4,0.8,0.3))));
  float light=0.72+0.28*diff;
  if(isGrass==0) {
    float lum=dot(c.rgb,vec3(0.299,0.587,0.114));
    c.rgb=mix(vec3(lum),c.rgb,0.75);
    c.rgb*=vec3(1.08,1.02,0.82);
  }
  if(isGrass==1){
    c.rgb*=vec3(1.12,1.0,0.80);
    c.rgb=mix(c.rgb,vec3(0.36,0.25,0.10),0.07);
    light=(0.52+0.22*diff)*mix(0.8,1.0,smoothstep(span.x,mix(span.x,span.y,0.8),localY))*0.82;
  }
  light*=0.68+0.32*selfVisibility(diff);
  // Ignore this plant's own impostor while receiving shadows from other plants.
  float shade=sceneShade(world,casterDepth+(isGrass==1 ? 0.3 : 1.0));
  light*=1.0-(isGrass==1 ? 0.4 : 0.5)*shade;
  float d=distance(cam,world);
  c.rgb*=cloudShadow(world,time);
  o=vec4(mix(c.rgb*light,vec3(0.62,0.75,0.88),1.0-exp(-d*d/310000.0)),1.0);
  // LOGDEPTH-OFF: gl_FragDepth=log2(1.0+1.0/gl_FragCoord.w)/log2(3001.0);
})";
const char* SKY_FS = R"(#version 330
uniform vec3 fwd, right, up, cloudCam; uniform vec2 res; uniform float time; out vec4 o;
const vec3 SUN=normalize(vec3(0.4,0.8,0.3));
float hash31(vec3 p){
  p=fract(p*0.1031); p+=dot(p,p.yzx+33.33); return fract((p.x+p.y)*p.z);
}
float skyNoise3(vec3 p){
  vec3 i=floor(p), f=fract(p); f=f*f*(3.0-2.0*f);
  return mix(mix(mix(hash31(i),hash31(i+vec3(1,0,0)),f.x),
                 mix(hash31(i+vec3(0,1,0)),hash31(i+vec3(1,1,0)),f.x),f.y),
             mix(mix(hash31(i+vec3(0,0,1)),hash31(i+vec3(1,0,1)),f.x),
                 mix(hash31(i+vec3(0,1,1)),hash31(i+vec3(1,1,1)),f.x),f.y),f.z);
}
float skyNoise2(vec2 p){
  vec2 i=floor(p), f=fract(p); f=f*f*(3.0-2.0*f);
  return mix(mix(hash31(vec3(i,0)),hash31(vec3(i+vec2(1,0),0)),f.x),
             mix(hash31(vec3(i+vec2(0,1),0)),hash31(vec3(i+vec2(1,1),0)),f.x),f.y);
}
float cirrusFbm(vec2 p){
  float v=0.0, a=0.5;
  for(int i=0;i<5;i++){ v+=a*skyNoise2(p); p=mat2(1.6,1.2,-1.2,1.6)*p+vec2(8.2,3.7); a*=0.5; }
  return v;
}
float softUnion(float a,float b){
  float h=clamp(0.5+0.5*(a-b)/0.22,0.0,1.0);
  return mix(b,a,h)+0.22*h*(1.0-h);
}
float cloudDensity(vec3 q,vec3 seed,float a,float b,in vec3 shape[7],int shapeCount){
  float s=1.0-length((q-vec3(0,-0.35,0))/vec3(0.76+0.30*a,0.31+0.13*b,0.65+0.30*b));
  for(int k=0;k<7;k++){
    if(k>=shapeCount) continue;
    vec3 r=shape[k];
    vec3 c=vec3((r.x-0.5)*1.65,-0.20+r.y*(0.36+0.65*b),(r.z-0.5)*1.15);
    vec3 rad=vec3(0.25+0.39*r.y,0.30+0.57*r.x,0.27+0.38*r.z);
    s=softUnion(s,1.0-length((q-c)/rad));
  }
  if(s < -0.65) return 0.0;
  vec3 p=q*3.6+seed;
  float n=0.55*skyNoise3(p)+0.29*skyNoise3(p*2.1+7.3)+0.16*skyNoise3(p*4.3+19.1);
  s+=(n-0.5)*1.35;
  return smoothstep(-0.07,0.28,s);
}
void cloudVolume(vec3 ro,vec3 rd,vec3 center,vec3 scale,vec3 seed,
                 inout float opacity,inout vec3 colorSum,inout float weight){
  vec3 q=(ro-center)/scale, v=rd/scale;
  float angle=hash31(seed+vec3(3,7,2))*6.28318;
  mat2 rot=mat2(cos(angle),sin(angle),-sin(angle),cos(angle));
  q.xz=rot*q.xz; v.xz=rot*v.xz;
  float aa=dot(v,v), mid=-dot(q,v)/aa;
  if(mid<=0.0) return;
  vec3 closest=q+mid*v;
  float disc=2.56-dot(closest,closest);
  if(disc<=0.0) return;
  float halfLen=sqrt(disc/aa);
  float entry=max(0.0,mid-halfLen), exitD=mid+halfLen;
  float ds=(exitD-entry)/36.0;
  float jitter=hash31(vec3(gl_FragCoord.xy,17.0));
  float trans=1.0; vec3 sum=vec3(0.0);
  vec3 ls=SUN/scale; ls.xz=rot*ls.xz;
  float shapeA=hash31(seed+vec3(1,4,9)), shapeB=hash31(seed+vec3(6,2,5));
  vec3 shape[7];
  int shapeCount=int(floor(2.0+4.0*shapeA))+1;
  for(int k=0;k<7;k++){
    if(k>=shapeCount) continue;
    float n=float(k);
    shape[k]=vec3(hash31(seed+vec3(n*3.7,2,1)),hash31(seed+vec3(4,n*4.3,8)),hash31(seed+vec3(9,3,n*5.1)));
  }
  for(int i=0;i<36;i++){
    float t=entry+(float(i)+0.25+0.5*jitter)*ds;
    vec3 p=q+v*t;
    float den=cloudDensity(p,seed,shapeA,shapeB,shape,shapeCount);
    if(den>0.002){
      float optical=cloudDensity(p+ls*55.0,seed,shapeA,shapeB,shape,shapeCount)*0.7
                   +cloudDensity(p+ls*135.0,seed,shapeA,shapeB,shape,shapeCount)*1.0;
      float sunLight=exp(-optical*1.5);
      float h=smoothstep(-0.7,0.8,p.y);
      vec3 ambient=mix(vec3(0.60,0.65,0.73),vec3(0.75,0.79,0.85),h);
      vec3 lit=ambient+vec3(0.25,0.21,0.15)*sunLight;
      float alpha=1.0-exp(-den*ds*0.012);
      sum+=trans*alpha*lit;
      trans*=1.0-alpha;
      if(trans<0.015) break;
    }
  }
  float alpha=1.0-trans;
  if(alpha>0.001){
    // Distance haze softens the more remote clouds.
    float haze=1.0-exp(-mid*0.000045);
    vec3 col=mix(sum/alpha,vec3(0.62,0.75,0.88),haze);
    colorSum+=col*alpha; weight+=alpha; opacity=max(opacity,alpha);
  }
}
void main(){
  vec2 ndc=gl_FragCoord.xy/res*2.0-1.0;
  vec3 d=normalize(fwd+(right*ndc.x*res.x/res.y+up*ndc.y)*0.57735);
  vec3 horizon=vec3(0.62,0.75,0.88);
  float e=max(d.y,0.0), sd=max(dot(d,SUN),0.0);
  vec3 c=mix(horizon,vec3(0.37,0.56,0.79),smoothstep(0.0,0.30,e));
  c=mix(c,vec3(0.16,0.32,0.56),smoothstep(0.24,0.9,e));
  c+=vec3(1.0,0.85,0.6)*(0.18*pow(sd,6.0)+0.35*pow(sd,60.0));
  c=mix(c,vec3(1.0,0.97,0.9),smoothstep(0.998542,0.99919,sd));
  if(d.y>0.025 && cloudCam.y<850.0){
    float planeDist=(1100.0-cloudCam.y)/d.y;
    vec3 origin=cloudCam+vec3(time*24.0,0.0,time*6.9);
    vec2 hit=origin.xz+d.xz*planeDist;
    const float cellSize=2100.0;
    vec2 cell=floor(hit/cellSize);
    float opacity=0.0, weight=0.0; vec3 colors=vec3(0.0);
    for(int z=-1;z<=1;z++) for(int x=-1;x<=1;x++){
      vec2 id=cell+vec2(x,z);
      float seed=hash31(vec3(id,7.1));
      if(seed<0.51) continue;
      vec2 jitter=vec2(hash31(vec3(id,12.3)),hash31(vec3(id,45.7)))-0.5;
      vec2 pos=(id+0.5+jitter*0.65)*cellSize;
      float size=mix(0.55,1.55,hash31(vec3(id,23.1)));
      vec3 center=vec3(pos.x,1060.0+seed*85.0,pos.y);
      cloudVolume(origin,d,center,vec3(520,330,440)*size,vec3(id*0.73,seed*19.0),
                  opacity,colors,weight);
    }
    float fade=smoothstep(0.025,0.09,d.y);
    if(weight>0.0) c=mix(c,colors/weight,opacity*fade);
    vec2 p=(origin.xz+d.xz*(3500.0-origin.y)/d.y)*0.00038;
    p=mat2(0.94,0.34,-0.34,0.94)*p;
    float warp=cirrusFbm(p*0.7+vec2(4.0,9.0));
    float streak=cirrusFbm(vec2(p.x*0.75,p.y*4.0)+vec2(warp*1.5,warp*0.8));
    float wisps=smoothstep(0.55,0.76,streak)*0.12*smoothstep(0.04,0.20,d.y);
    c=mix(c,vec3(0.91,0.94,0.98),wisps*(1.0-opacity));
  }

  o=vec4(c,1.0); })";
// Keeps only the very bright parts of the frame (drawn at half size)
const char* BRIGHT_FS = R"(#version 330
uniform sampler2D scene; uniform vec2 res; out vec4 o;
void main(){ vec3 c=texture(scene,gl_FragCoord.xy/res).rgb;
  o=vec4(c*smoothstep(0.84,1.0,dot(c,vec3(0.21,0.72,0.07))),1.0); })";

// Adds bloom (blurred mip levels of the bright pass) and a sun lens flare
const char* POST_FS = R"(#version 330
uniform sampler2D scene, bloom, sceneDepth;
uniform vec2 res, sunUV; uniform float sunFront;
uniform mat4 previousVP; uniform vec3 cameraPos, cameraForward, cameraRight, cameraUp; uniform int motionBlur;
out vec4 o;
float linearDepth(float z){
  // LOGDEPTH-OFF: return exp2(z*log2(3001.0))-1.0;
  float ndc=z*2.0-1.0;
  return (2.0*0.1*3000.0)/(3000.0+0.1-ndc*(3000.0-0.1));
}
vec3 sceneColor(vec2 uv){
  vec3 original=texture(scene,uv).rgb;
  if(motionBlur==0) return original;
  float depth=texture(sceneDepth,uv).r;
  vec2 ndc=uv*2.0-1.0;
  vec3 ray=cameraForward+0.57735027*(cameraRight*ndc.x*res.x/res.y+cameraUp*ndc.y);
  vec4 world=vec4(cameraPos+ray*linearDepth(depth),1.0);
  vec4 last=previousVP*world;
  if(last.w<=0.0) return original;
  vec2 oldUV=last.xy/last.w*0.5+0.5;
  vec2 velocity=(uv-oldUV)*0.65;
  float len=length(velocity);
  if(len<0.00015) return original;
  velocity*=min(1.0,0.035/len);
  float ref=linearDepth(depth), total=1.0;
  vec3 col=original;
  for(int i=1;i<=10;i++){
    float t=float(i)/10.0;
    vec2 sampleUV=clamp(uv-velocity*t,vec2(0.001),vec2(0.999));
    float sd=linearDepth(texture(sceneDepth,sampleUV).r);
    float w=(1.0-t*0.5)*(1.0-smoothstep(0.025,0.18,abs(sd-ref)/max(ref,1.0)));
    col+=texture(scene,sampleUV).rgb*w; total+=w;
  }
  return col/total;
}
float disc(vec2 p,float r){ return smoothstep(r,r*0.7,length(p)); }
const vec2 BLOOM_DIRS[8]=vec2[8](vec2(1.0,0.0),vec2(0.707105483,0.707108080),vec2(-0.00000367320510,1.0),vec2(-0.707110677,0.707102885),vec2(-1.0,-0.00000734641021),vec2(-0.707100288,-0.707113275),vec2(0.0000110196153,-1.0),vec2(0.707115872,-0.707097690));
void main(){
  vec2 uv=gl_FragCoord.xy/res, asp=vec2(res.x/res.y,1.0);
  vec3 c=sceneColor(uv), glow=vec3(0.0);
  for(int l=1;l<=6;l++){
    vec2 px=exp2(float(l))*2.0/res;
    float a=float(l)*0.4, ca=cos(a), sa=sin(a);
    for(int i=0;i<8;i++){
      vec2 b=BLOOM_DIRS[i];
      vec2 dir=vec2(ca*b.x-sa*b.y,sa*b.x+ca*b.y);
      glow+=textureLod(bloom,uv+dir*px*1.2,float(l)).rgb/48.0;
    }
  }
  c+=glow*0.9;
  float vis=0.0;                                  // how much of the sun is unobstructed
  if(sunFront>0.5 && all(greaterThan(sunUV,vec2(0.0))) && all(lessThan(sunUV,vec2(1.0)))){
    for(int i=0;i<12;i++){ float a=float(i)*0.5236;
      vec3 t=texture(scene,sunUV+vec2(cos(a),sin(a))*0.006/asp).rgb;
      vis+=smoothstep(0.88,0.97,dot(t,vec3(0.21,0.72,0.07)))/12.0; }
    vec2 e=min(sunUV,1.0-sunUV); vis*=smoothstep(0.0,0.08,min(e.x,e.y));
  }
  if(vis>0.0){
    vec2 p=(uv-sunUV)*asp, axis=vec2(0.5)-sunUV;
    vec3 fl=vec3(1.0,0.8,0.5)*(0.25*exp(-length(p)*9.0)+0.30*exp(-abs(p.y)*220.0)*exp(-abs(p.x)*3.0));
    float k[5]=float[](0.45,0.8,1.25,1.6,2.1), r[5]=float[](0.025,0.055,0.018,0.09,0.04);
    vec3 tint[5]=vec3[](vec3(0.5,0.8,1.0),vec3(0.4,1.0,0.6),vec3(1.0,0.7,0.4),vec3(0.6,0.5,1.0),vec3(1.0,0.5,0.5));
    for(int i=0;i<5;i++) fl+=tint[i]*disc((uv-sunUV-axis*k[i])*asp,r[i])*0.09;
    fl+=vec3(0.5,0.7,1.0)*exp(-pow((length((uv-0.5-axis)*asp)-0.32)*45.0,2.0))*0.07;
    c+=fl*vis;
  }
  const float TONE_EXPOSURE=1.10;
  const float TONE_SATURATION=1.05;
  vec3 x=c*TONE_EXPOSURE;
  c=(x*(2.51*x+0.03))/(x*(2.43*x+0.59)+0.14);
  float toneLum=dot(c,vec3(0.299,0.587,0.114));
  c=clamp(mix(vec3(toneLum),c,TONE_SATURATION),0.0,1.0);
  o=vec4(c,1.0); })";

struct Cell { int first, count; float x, z; };
struct Species {
    std::vector<Cell> cells;            // grass only: instance ranges per map square
    Texture2D atlas{};
    float radius = 1, centerH = 0, scale = 1, turn = 0, width = 1, maxDist = 1e6f, cutoff = 0.35f, vary = 0, nearDist = 0;
    unsigned selfFbo=0, selfDepth=0; Matrix lightVP=MatrixIdentity();
    std::vector<Vector4> inst;
    unsigned vao = 0, vbo = 0;
};

// ---------- Bake all views into one VRAM atlas ----------
static bool bake(const char* file, Shader sh, Species& s, float turn, int res = RES, float height = TREE_H) {
    s.turn = turn;
    if (!FileExists(file)) { TraceLog(LOG_ERROR, "Missing %s", file); return false; }
    Model m = LoadModel(file);
    if (m.meshCount == 0) return false;
    BoundingBox b = GetModelBoundingBox(m);
    Vector3 c = Vector3Scale(Vector3Add(b.min, b.max), 0.5f);
    s.radius = Vector3Distance(b.min, b.max) * 0.5f;
    s.centerH = c.y - b.min.y;
    float wide = std::max({ b.max.x - b.min.x, b.max.z - b.min.z, 0.001f });
    s.scale = height / std::max(b.max.y - b.min.y, 0.001f);
    if (height < TREE_H) s.scale = std::min(s.scale, 4 / wide);   // keep flat grass patches sane
    s.width = wide * s.scale;
    for (int i = 0; i < m.materialCount; i++) {
        m.materials[i].shader = sh;
        Texture2D& t = m.materials[i].maps[MATERIAL_MAP_ALBEDO].texture;
        GenTextureMipmaps(&t);
        SetTextureFilter(t, TEXTURE_FILTER_TRILINEAR);
    }
    int isGrass = height < TREE_H ? 1 : 0;
    Vector2 span = { b.min.y, b.max.y };
    SetShaderValue(sh, GetShaderLocation(sh, "isGrass"), &isGrass, SHADER_UNIFORM_INT);
    SetShaderValue(sh, GetShaderLocation(sh, "span"), &span, SHADER_UNIFORM_VEC2);
    // Sun depth map of the tree, used to shadow every captured view
    const int SM = 4096, SLOT = 15;
    float r = s.radius;
    RenderTexture2D sm{};
    sm.id = rlLoadFramebuffer();
    sm.texture.width = sm.texture.height = SM;
    unsigned smDepth = rlLoadTextureDepth(SM, SM, false);
    rlFramebufferAttach(sm.id, smDepth, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
    // Turning the sun backwards here, then the finished tree forwards, keeps world shadows correct
    Vector3 sun = Vector3RotateByAxisAngle(Vector3Normalize({ 0.4f, 0.8f, 0.3f }), { 0, 1, 0 }, -turn);
    SetShaderValue(sh, GetShaderLocation(sh, "sunDir"), &sun, SHADER_UNIFORM_VEC3);
    Matrix lightView = MatrixLookAt(Vector3Add(c, Vector3Scale(sun, r * 2)), c, { 0, 1, 0 });
    Matrix lightProj = MatrixOrtho(-r, r, -r, r, r * 0.1, r * 4);
    int useLoc = GetShaderLocation(sh, "useShadow"), off = 0, on = 1, slot = SLOT;
    SetShaderValue(sh, useLoc, &off, SHADER_UNIFORM_INT);
    BeginTextureMode(sm);
    ClearBackground(BLANK);
    rlEnableDepthTest();
    rlDisableBackfaceCulling();
    rlSetMatrixProjection(lightProj);
    rlSetMatrixModelview(lightView);
    for (int k = 0; k < m.meshCount; k++)
        DrawMesh(m.meshes[k], m.materials[m.meshMaterial[k]], m.transform);
    EndTextureMode();

    SetShaderValue(sh, useLoc, &on, SHADER_UNIFORM_INT);
    SetShaderValue(sh, GetShaderLocation(sh, "shadowMap"), &slot, SHADER_UNIFORM_INT);
    rlEnableShader(sh.id);
    rlSetUniformMatrix(GetShaderLocation(sh, "lightVP"), MatrixMultiply(lightView, lightProj));
    rlActiveTextureSlot(SLOT);
    rlEnableTexture(smDepth);
    rlActiveTextureSlot(0);

    int w = res * YAWS, h = res * PITCHES, fmt = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
    RenderTexture2D rt{};
    rt.id = rlLoadFramebuffer();
    rt.texture = { rlLoadTexture(nullptr, w, h, fmt, 1), w, h, 1, fmt };
    unsigned depth = rlLoadTextureDepth(w, h, true);
    rlFramebufferAttach(rt.id, rt.texture.id, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
    rlFramebufferAttach(rt.id, depth, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_RENDERBUFFER, 0);
    if (!rt.texture.id || !rlFramebufferComplete(rt.id)) { TraceLog(LOG_ERROR, "Atlas allocation failed"); return false; }

    BeginTextureMode(rt);
    ClearBackground(BLANK);
    rlEnableDepthTest();
    rlDisableBackfaceCulling();
    rlDisableColorBlend();
    for (int i = 0; i < PITCHES; i++)
        for (int j = 0; j < YAWS; j++) {
            float p = -PI / 2 + PI * i / (PITCHES - 1), y = 2 * PI * j / YAWS;
            Vector3 dir = { cosf(p) * sinf(y), sinf(p), cosf(p) * cosf(y) };
            Vector3 up = Vector3CrossProduct(dir, { cosf(y), 0, -sinf(y) });
            rlViewport(j * res, i * res, res, res);
            rlSetMatrixProjection(MatrixOrtho(-r, r, -r, r, r * 0.1, r * 4));
            rlSetMatrixModelview(MatrixLookAt(Vector3Add(c, Vector3Scale(dir, r * 2)), c, up));
            for (int k = 0; k < m.meshCount; k++)
                DrawMesh(m.meshes[k], m.materials[m.meshMaterial[k]], m.transform);
        }
    rlEnableColorBlend();
    EndTextureMode();
    rlUnloadFramebuffer(rt.id);          // frees the temporary depth buffer, keeps the atlas
    rlActiveTextureSlot(SLOT);
    rlDisableTexture();
    rlActiveTextureSlot(0);
    rlUnloadFramebuffer(sm.id);          // also frees the shadow map

    s.atlas = rt.texture;
    GenTextureMipmaps(&s.atlas);
    SetTextureFilter(s.atlas, TEXTURE_FILTER_TRILINEAR);
    SetTextureWrap(s.atlas, TEXTURE_WRAP_CLAMP);
    for (int i = 0; i < m.materialCount; i++) m.materials[i].shader.id = rlGetShaderIdDefault();
    UnloadModel(m);                      // only the atlas is needed from here on
    return true;
}

static Mesh makeTerrain() {
    int n = (int)(WORLD / STEP);
    Mesh m{};
    m.vertexCount = n * n * 6;
    m.triangleCount = n * n * 2;
    m.vertices = (float*)MemAlloc(m.vertexCount * 3 * sizeof(float));
    m.normals = (float*)MemAlloc(m.vertexCount * 3 * sizeof(float));
    const int off[6][2] = { {0,0},{0,1},{1,0},{1,0},{0,1},{1,1} };
    int v = 0;
    for (int z = 0; z < n; z++)
        for (int x = 0; x < n; x++)
            for (auto& o : off) {
                float px = (x + o[0]) * STEP - WORLD / 2, pz = (z + o[1]) * STEP - WORLD / 2;
                Vector3 nr = Vector3Normalize({ ground(px - 1, pz) - ground(px + 1, pz), 2,
                                                ground(px, pz - 1) - ground(px, pz + 1) });
                m.vertices[v] = px; m.vertices[v + 1] = ground(px, pz); m.vertices[v + 2] = pz;
                m.normals[v] = nr.x; m.normals[v + 1] = nr.y; m.normals[v + 2] = nr.z;
                v += 3;
            }
    UploadMesh(&m, false);
    return m;
}

int main() {
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT | FLAG_MSAA_4X_HINT);
    InitWindow(1600, 900, "Impostor Engine");
    InitAudioDevice();
    auto gpuGen=reinterpret_cast<GenQueriesFn>(rlGetProcAddress("glGenQueries"));
    auto gpuBegin=reinterpret_cast<BeginQueryFn>(rlGetProcAddress("glBeginQuery"));
    auto gpuEnd=reinterpret_cast<EndQueryFn>(rlGetProcAddress("glEndQuery"));
    auto gpuGet=reinterpret_cast<GetQueryivFn>(rlGetProcAddress("glGetQueryObjectiv"));
    auto gpuGet64=reinterpret_cast<GetQueryui64vFn>(rlGetProcAddress("glGetQueryObjectui64v"));
    bool gpuTimerSupported=gpuGen&&gpuBegin&&gpuEnd&&gpuGet&&gpuGet64;
    unsigned int gpuQueries[6][3]={};
    bool gpuPending[6][3]={};
    if(gpuTimerSupported) gpuGen(18,&gpuQueries[0][0]);
    float gpuMs[6]={};
    bool showGpuProfile=false; int gpuFrame=0;
    ChangeDirectory(GetApplicationDirectory());

    bool ambientLoaded=false;
    Music ambientMusic[2]={};
    bool footstepLoaded=false;
    Sound footstepSounds[4]={};
    if (IsAudioDeviceReady()) {
        ambientMusic[0]=LoadMusicStream("ambient.mp3");
        ambientMusic[1]=LoadMusicStream("ambient.mp3");
        ambientLoaded=ambientMusic[0].frameCount>0 && ambientMusic[1].frameCount>0;
        if (ambientLoaded) {
            SetMusicVolume(ambientMusic[0],0.35f);
            SetMusicVolume(ambientMusic[1],0.0f);
            PlayMusicStream(ambientMusic[0]);
        }
        constexpr int footstepRate=22050;
        for (int variation=0; variation<4; variation++) {
            constexpr int frameCount=footstepRate*9/50;
            short* samples=(short*)calloc(frameCount,sizeof(short));
            unsigned int seed=0x1A2B3C4Du+(unsigned int)variation*0x9E3779B9u;
            float filteredNoise=0.0f;
            for (int i=0;i<frameCount;i++) {
                seed=(seed*1664525u+1013904223u);
                float noise=((seed>>16)&0xFFFF)/32767.5f-1.0f;
                filteredNoise=filteredNoise*0.78f+noise*0.22f;
                float t=(float)i/footstepRate;
                float impact=expf(-t*38.0f)*(1.0f-expf(-t*240.0f));
                float thump=(sinf(2.0f*PI*(72.0f+variation*2.0f)*t)
                    +0.32f*sinf(2.0f*PI*137.0f*t))*expf(-t*17.0f);
                float scrape=filteredNoise*expf(-t*32.0f);
                float sample=thump*0.58f+impact*0.30f+scrape*0.12f;
                samples[i]=(short)(Clamp(sample,-1.0f,1.0f)*32767.0f);
            }
            Wave wave={frameCount,(unsigned int)footstepRate,16,1,samples};
            footstepSounds[variation]=LoadSoundFromWave(wave);
            free(samples);
        }
        footstepLoaded=footstepSounds[0].frameCount>0;
        SetMasterVolume(1.0f);
    }

    Shader capture = LoadShaderFromMemory(MESH_VS, CAPTURE_FS);
    Shader groundSh = LoadShaderFromMemory(MESH_VS, GROUND_FS);
    Shader treeSh = LoadShaderFromMemory(TREE_VS, TREE_FS);
    Shader nearSh = LoadShaderFromMemory(NEAR_VS, NEAR_FS);

    Shader sky = LoadShaderFromMemory(nullptr, SKY_FS);
    Shader bright = LoadShaderFromMemory(nullptr, BRIGHT_FS), post = LoadShaderFromMemory(nullptr, POST_FS);
    int locTreeShadowPass=GetShaderLocation(treeSh,"shadowPass"), locTreeMvp=GetShaderLocation(treeSh,"mvp"), locTreeCam=GetShaderLocation(treeSh,"cam"), locTreeGrid=GetShaderLocation(treeSh,"grid"), locTreeTime=GetShaderLocation(treeSh,"time");
    int locTreeMaxDist=GetShaderLocation(treeSh,"maxDist"), locTreeNearDist=GetShaderLocation(treeSh,"nearDist"), locTreeVary=GetShaderLocation(treeSh,"vary"), locTreeCutoff=GetShaderLocation(treeSh,"cutoff"), locTreeTurn=GetShaderLocation(treeSh,"turn"), locTreeRadius=GetShaderLocation(treeSh,"radius"), locTreeCenterH=GetShaderLocation(treeSh,"centerH"), locTreeShadowTex=GetShaderLocation(treeSh,"shadowTex");
    int locGroundAtlas=GetShaderLocation(groundSh,"grassAtlas"), locGroundTile=GetShaderLocation(groundSh,"grassTileSize"), locGroundCam=GetShaderLocation(groundSh,"cam"), locGroundTime=GetShaderLocation(groundSh,"time"), locGroundShadow=GetShaderLocation(groundSh,"shadowTex");
    int locNearTime=GetShaderLocation(nearSh,"time"), locNearShadow=GetShaderLocation(nearSh,"shadowTex"), locNearSelfShadow=GetShaderLocation(nearSh,"selfShadow"), locNearFarWeight=GetShaderLocation(nearSh,"farWeight"), locNearCasterDepth=GetShaderLocation(nearSh,"casterDepth"), locNearLightVP=GetShaderLocation(nearSh,"localLightVP"), locNearCam=GetShaderLocation(nearSh,"cam"), locNearIsGrass=GetShaderLocation(nearSh,"isGrass"), locNearSpan=GetShaderLocation(nearSh,"span");
    int locSkyCloudCam=GetShaderLocation(sky,"cloudCam"), locSkyFwd=GetShaderLocation(sky,"fwd"), locSkyRight=GetShaderLocation(sky,"right"), locSkyUp=GetShaderLocation(sky,"up"), locSkyRes=GetShaderLocation(sky,"res"), locSkyTime=GetShaderLocation(sky,"time");
    int locBrightRes=GetShaderLocation(bright,"res"), locBrightScene=GetShaderLocation(bright,"scene");
    int locPostRes=GetShaderLocation(post,"res"), locPostSunUV=GetShaderLocation(post,"sunUV"), locPostSunFront=GetShaderLocation(post,"sunFront"), locPostMotionBlur=GetShaderLocation(post,"motionBlur"), locPostCameraPos=GetShaderLocation(post,"cameraPos"), locPostCameraForward=GetShaderLocation(post,"cameraForward"), locPostCameraRight=GetShaderLocation(post,"cameraRight"), locPostCameraUp=GetShaderLocation(post,"cameraUp"), locPostPreviousVP=GetShaderLocation(post,"previousVP"), locPostSceneDepth=GetShaderLocation(post,"sceneDepth"), locPostScene=GetShaderLocation(post,"scene"), locPostBloom=GetShaderLocation(post,"bloom");
    RenderTexture2D frame{}, half{};
    Matrix previousVP=MatrixIdentity();
    Vector3 previousPos{}, previousForward{};
    bool haveHistory=false;
    Species sp[3], grass[3];            // tree and grass, each at 3 rotations
    std::vector<Species> underbrush(3), flowers(3);
    std::vector<Species*> all = { &sp[0], &sp[1], &sp[2], &grass[0], &grass[1], &grass[2], &underbrush[0], &underbrush[1], &underbrush[2], &flowers[0], &flowers[1], &flowers[2] };
    if (!bake("tree.glb", capture, sp[0], 0) || !bake("tree.glb", capture, sp[1], 2 * PI / 3) ||
        !bake("tree.glb", capture, sp[2], 4 * PI / 3) ||
        !bake("grass.glb", capture, grass[0], 0, GRASS_RES, 1.2f) ||
        !bake("grass.glb", capture, grass[1], 2 * PI / 3, GRASS_RES, 1.2f) ||
        !bake("grass.glb", capture, grass[2], 4 * PI / 3, GRASS_RES, 1.2f) ||
        !bake("flower.glb", capture, flowers[0], 0, GRASS_RES, 1.2f) ||
        !bake("flower.glb", capture, flowers[1], 2 * PI / 3, GRASS_RES, 1.2f) ||
        !bake("flower.glb", capture, flowers[2], 4 * PI / 3, GRASS_RES, 1.2f)) {
        while (!WindowShouldClose()) {
            BeginDrawing(); ClearBackground(BLACK);
            DrawText("Could not load/bake tree.glb, grass.glb, or flower.glb (see console)", 40, 40, 24, RED);
            EndDrawing();
        }
        CloseWindow();
        return 1;
    }

    // Keep real meshes for close viewing. Distant plants use the baked views.
    Model nearTree=LoadModel("tree.glb"), nearGrass=LoadModel("grass.glb");
    BoundingBox treeBounds=GetModelBoundingBox(nearTree), grassBounds=GetModelBoundingBox(nearGrass);
    // Estimate the trunk center and radius from the bark mesh near its base.
    Vector3 treeMid=Vector3Scale(Vector3Add(treeBounds.min,treeBounds.max),0.5f);
    Vector2 trunkOffset={0,0};
    float treeLocalHeight=treeBounds.max.y-treeBounds.min.y;
    float trunkRadiusLocal=treeLocalHeight*0.045f;
    if (nearTree.meshCount>0 && nearTree.meshes[0].vertices) {
        const Mesh& bark=nearTree.meshes[0];
        Vector2 center={0,0}; int count=0;
        for(int i=0;i<bark.vertexCount;i++){
            const float* v=bark.vertices+i*3;
            if(v[1]<treeBounds.min.y+treeLocalHeight*0.075f){
                center.x+=v[0]; center.y+=v[2]; count++;
            }
        }
        if(count>0){
            center.x/=count; center.y/=count;
            trunkOffset={center.x-treeMid.x,center.y-treeMid.z};
            std::vector<float> radii;
            for(int i=0;i<bark.vertexCount;i++){
                const float* v=bark.vertices+i*3;
                float h=(v[1]-treeBounds.min.y)/treeLocalHeight;
                if(h>=0.10f && h<=0.20f)
                    radii.push_back(hypotf(v[0]-center.x,v[2]-center.y));
            }
            if(!radii.empty()){
                std::sort(radii.begin(),radii.end());
                trunkRadiusLocal=radii[(int)((radii.size()-1)*0.75f)];
                trunkRadiusLocal=Clamp(trunkRadiusLocal,treeLocalHeight*0.025f,treeLocalHeight*0.085f);
            }
        }
    }
    float trunkHeightLocal=treeLocalHeight*0.38f;
    for (int i=0;i<nearTree.materialCount;i++) nearTree.materials[i].shader=nearSh;
    for (int i=0;i<nearGrass.materialCount;i++) nearGrass.materials[i].shader=nearSh;
    for (auto& s : sp) s.nearDist=32.0f;
    for (auto& s : grass) s.nearDist=8.0f;
    // Bake a depth map in model space for each close-up orientation.
    auto makeSelfShadow=[&](Model& model,BoundingBox bounds,Species& species){
        const int resolution=1024;
        Vector3 center=Vector3Scale(Vector3Add(bounds.min,bounds.max),0.5f);
        float radius=Vector3Distance(bounds.min,bounds.max)*0.5f;
        Vector3 sun=Vector3RotateByAxisAngle(Vector3Normalize({0.4f,0.8f,0.3f}),{0,1,0},-species.turn);
        Matrix view=MatrixLookAt(Vector3Add(center,Vector3Scale(sun,radius*2)),center,{0,1,0});
        Matrix proj=MatrixOrtho(-radius,radius,-radius,radius,radius*0.1f,radius*4);
        species.lightVP=MatrixMultiply(view,proj);
        species.selfFbo=rlLoadFramebuffer();
        species.selfDepth=rlLoadTextureDepth(resolution,resolution,false);
        rlFramebufferAttach(species.selfFbo,species.selfDepth,RL_ATTACHMENT_DEPTH,RL_ATTACHMENT_TEXTURE2D,0);
        RenderTexture2D target{};
        target.id=species.selfFbo;
        target.texture.width=target.texture.height=resolution;
        int off=0;
        SetShaderValue(capture,GetShaderLocation(capture,"useShadow"),&off,SHADER_UNIFORM_INT);
        BeginTextureMode(target);
        ClearBackground(BLACK);
        rlEnableDepthTest(); rlDisableBackfaceCulling();
        rlSetMatrixProjection(proj); rlSetMatrixModelview(view);
        for(int k=0;k<model.meshCount;k++){
            Material mat=model.materials[model.meshMaterial[k]];
            mat.shader=capture;
            DrawMesh(model.meshes[k],mat,model.transform);
        }
        EndTextureMode();
    };
    for(auto& s : sp) makeSelfShadow(nearTree,treeBounds,s);
    for(auto& s : grass) makeSelfShadow(nearGrass,grassBounds,s);
    for(auto& s : flowers){ s.maxDist=480; s.cutoff=0.35f; s.vary=0; s.nearDist=0.01f; }
    for(int i=0;i<3;i++){
        underbrush[i].atlas=sp[i].atlas;
        underbrush[i].radius=sp[i].radius; underbrush[i].centerH=sp[i].centerH;
        underbrush[i].scale=sp[i].scale; underbrush[i].turn=sp[i].turn;
        underbrush[i].cutoff=sp[i].cutoff; underbrush[i].maxDist=sp[i].maxDist;
        underbrush[i].nearDist=0.01f; underbrush[i].vary=0;
    }    // Patches: a noise field decides where groves are
    SetRandomSeed(1234);
    auto rnd = [] { return GetRandomValue(0, 10000) / 10000.0f; };
    for (float z = -WORLD / 2 + 8; z < WORLD / 2 - 8; z += 6)
        for (float x = -WORLD / 2 + 8; x < WORLD / 2 - 8; x += 6) {
            float px = x + rnd() * 5 - 2.5f, pz = z + rnd() * 5 - 2.5f;
            if (fbm(px / 180 + 37, pz / 180 + 11) < 0.2f || rnd() < 0.25f) continue;
            Species& s = sp[GetRandomValue(0, 2)];
            s.inst.push_back({ px, ground(px, pz) - 0.3f, pz, s.scale * (0.7f + rnd() * 0.6f) });
        }
    const float underbrushDensity=0.55f;
    for(float z=-WORLD/2+8;z<WORLD/2-8;z+=3)
        for(float x=-WORLD/2+8;x<WORLD/2-8;x+=3){
            float px=x+rnd()*2.5f-1.25f, pz=z+rnd()*2.5f-1.25f;
            float grove=fbm(px/180+37,pz/180+11);
            float probability=Clamp(1.0f-fabsf(grove-0.2f)/0.12f,0.0f,1.0f)*underbrushDensity;
            if(rnd()<0.30f || rnd()>probability) continue;
            Species& s=underbrush[GetRandomValue(0,2)];
            float size=0.12f+rnd()*0.26f;
            s.inst.push_back({px,ground(px,pz)-0.3f,pz,s.scale*size});
        }    // Grass everywhere, spaced to suit the model's width
    float gap = Clamp(grass[0].width * 0.26f, 0.70f, 1.00f);
    const float CELL = 64;
    for (float cz = -WORLD / 2; cz < WORLD / 2; cz += CELL)
        for (float cx = -WORLD / 2; cx < WORLD / 2; cx += CELL) {
            int first[3];
            for (int v = 0; v < 3; v++) first[v] = (int)grass[v].inst.size();
            for (float z = cz; z < cz + CELL; z += gap)
                for (float x = cx; x < cx + CELL; x += gap) {
                    float px = x + (rnd() - 0.5f) * gap, pz = z + (rnd() - 0.5f) * gap;
                    float patch = 0.65f * fbm(px / 38.0f + 19, pz / 38.0f + 7)
                                + 0.35f * fbm(px / 11.0f - 8, pz / 11.0f + 21);
                    float cover = Clamp(0.86f + patch * 0.65f, 0.65f, 1.0f);
                    if (rnd() > cover) continue;
                    Species& s = grass[GetRandomValue(0, 2)];
                    float size = (0.80f + 0.25f * cover) * (0.80f + rnd() * 0.4f);
                    s.inst.push_back({ px, ground(px, pz) - 0.05f, pz, s.scale * size });
                }
            for (int v = 0; v < 3; v++)      // shuffle, so drawing part of a square thins it evenly
                for (int i = (int)grass[v].inst.size() - 1; i > first[v]; i--)
                    std::swap(grass[v].inst[i], grass[v].inst[GetRandomValue(first[v], i)]);
            for (int v = 0; v < 3; v++)
                grass[v].cells.push_back({ first[v], (int)grass[v].inst.size() - first[v], cx + CELL / 2, cz + CELL / 2 });
        }

    const float FLOWER_DENSITY=0.015f, FLOWER_SCALE_MIN=0.85f, FLOWER_SCALE_RANGE=0.35f;
    for(size_t cell=0;cell<grass[0].cells.size();cell++){
        int first[3];
        for(int v=0;v<3;v++) first[v]=(int)flowers[v].inst.size();
        for(int g=0;g<3;g++){
            const Cell& gc=grass[g].cells[cell];
            for(int i=gc.first;i<gc.first+gc.count;i++) if(rnd()<FLOWER_DENSITY){
                int fi=GetRandomValue(0,2); Species& f=flowers[fi];
                float size=FLOWER_SCALE_MIN+rnd()*FLOWER_SCALE_RANGE;
                flowers[fi].inst.push_back({grass[g].inst[i].x,grass[g].inst[i].y,grass[g].inst[i].z,f.scale*size});
            }
        }
        for(int v=0;v<3;v++){
            for(int i=(int)flowers[v].inst.size()-1;i>first[v];i--)
                std::swap(flowers[v].inst[i],flowers[v].inst[GetRandomValue(first[v],i)]);
            flowers[v].cells.push_back({first[v],(int)flowers[v].inst.size()-first[v],grass[0].cells[cell].x,grass[0].cells[cell].z});
        }
    }
    for (auto& s : grass) { s.maxDist = 480; s.cutoff = 0.35f; s.vary = 0.55f; }
    for (Species* ptr : all) { Species& s = *ptr;
        if (s.inst.empty()) continue;
        s.vao = rlLoadVertexArray();
        rlEnableVertexArray(s.vao);
        s.vbo = rlLoadVertexBuffer(s.inst.data(), (int)(s.inst.size() * sizeof(Vector4)), false);
        rlSetVertexAttribute(0, 4, RL_FLOAT, false, 0, 0);
        rlEnableVertexAttribute(0);
        rlSetVertexAttributeDivisor(0, 1);
        rlDisableVertexArray();
    }

    Mesh terrain = makeTerrain();
    Material groundMat = LoadMaterialDefault();
    groundMat.shader = groundSh;

    Vector3 pos = { 0, ground(0, 0) + 1.75f, 0 };
    float yaw = 0.7f, pitch = -0.10f, speed = 40;
    constexpr float eyeHeight=1.75f;
    bool flying=false, grounded=true;
    float verticalSpeed=0, lastSpace=-10, bobPhase=0, bobAmount=0, landingShake=0;
    float previousBobCos=1.0f;
    float visualEyeY=pos.y;
    Vector3 walkVelocity={0,0,0};
    SetExitKey(KEY_NULL);                // Escape unlocks the mouse instead of quitting
    DisableCursor();
    bool locked = true;
    int skip = 2;                        // ignore the mouse jump right after locking
    int activeAmbient=0;
    bool ambientCrossfading=false;
    float ambientCrossfade=0.0f;
    constexpr float ambientCrossfadeDuration=4.0f;

    auto updateAmbient=[&](float simDt) {
        if (!ambientLoaded || !IsAudioDeviceReady()) return;
        UpdateMusicStream(ambientMusic[0]);
        UpdateMusicStream(ambientMusic[1]);

        int nextAmbient=1-activeAmbient;
        float remaining=GetMusicTimeLength(ambientMusic[activeAmbient])-GetMusicTimePlayed(ambientMusic[activeAmbient]);
        if (!ambientCrossfading && remaining>0.0f && remaining<=ambientCrossfadeDuration) {
            SeekMusicStream(ambientMusic[nextAmbient],0.0f);
            SetMusicVolume(ambientMusic[nextAmbient],0.0f);
            PlayMusicStream(ambientMusic[nextAmbient]);
            ambientCrossfading=true;
            ambientCrossfade=0.0f;
        }

        if (ambientCrossfading) {
            ambientCrossfade=std::min(ambientCrossfade+simDt,ambientCrossfadeDuration);
            float t=ambientCrossfade/ambientCrossfadeDuration;
            float fade=t*t*(3.0f-2.0f*t);
            SetMusicVolume(ambientMusic[activeAmbient],0.35f*(1.0f-fade));
            SetMusicVolume(ambientMusic[nextAmbient],0.35f*fade);
            if (t>=1.0f) {
                StopMusicStream(ambientMusic[activeAmbient]);
                SeekMusicStream(ambientMusic[activeAmbient],0.0f);
                SetMusicVolume(ambientMusic[activeAmbient],0.0f);
                activeAmbient=nextAmbient;
                ambientCrossfading=false;
                ambientCrossfade=0.0f;
                SetMusicVolume(ambientMusic[activeAmbient],0.35f);
            }
        } else if (!IsMusicStreamPlaying(ambientMusic[activeAmbient])) {
            SeekMusicStream(ambientMusic[activeAmbient],0.0f);
            SetMusicVolume(ambientMusic[activeAmbient],0.35f);
            PlayMusicStream(ambientMusic[activeAmbient]);
        }
    };

    auto drawFoliage = [&](int shadowPass) {
        rlDrawRenderBatchActive();
        rlEnableShader(treeSh.id);
        rlSetUniform(locTreeShadowPass, &shadowPass, RL_SHADER_UNIFORM_INT, 1);
        rlEnableShader(treeSh.id);
        rlSetUniformMatrix(locTreeMvp, MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection()));
        rlSetUniform(locTreeCam, &pos, RL_SHADER_UNIFORM_VEC3, 1);
        Vector2 grid = { (float)YAWS, (float)PITCHES };
        rlSetUniform(locTreeGrid, &grid, RL_SHADER_UNIFORM_VEC2, 1);
        float windTime = (float)GetTime();
        rlSetUniform(locTreeTime, &windTime, RL_SHADER_UNIFORM_FLOAT, 1);
        for (Species* ptr : all) { Species& s = *ptr;
            if (s.inst.empty()) continue;
            if(shadowPass!=1 && !s.cells.empty()) std::sort(s.cells.begin(),s.cells.end(),[&](const Cell& a,const Cell& b){
                float ax=a.x-pos.x, az=a.z-pos.z, bx=b.x-pos.x, bz=b.z-pos.z;
                return ax*ax+az*az < bx*bx+bz*bz;
            });
            float maxDist = shadowPass==1 ? 1e6f : s.maxDist;
            rlSetUniform(locTreeMaxDist, &maxDist, RL_SHADER_UNIFORM_FLOAT, 1);
            rlSetUniform(locTreeNearDist, &s.nearDist, RL_SHADER_UNIFORM_FLOAT, 1);
            rlSetUniform(locTreeVary, &s.vary, RL_SHADER_UNIFORM_FLOAT, 1);
            rlSetUniform(locTreeCutoff, &s.cutoff, RL_SHADER_UNIFORM_FLOAT, 1);
            rlSetUniform(locTreeTurn, &s.turn, RL_SHADER_UNIFORM_FLOAT, 1);
            rlSetUniform(locTreeRadius, &s.radius, RL_SHADER_UNIFORM_FLOAT, 1);
            rlSetUniform(locTreeCenterH, &s.centerH, RL_SHADER_UNIFORM_FLOAT, 1);
            rlActiveTextureSlot(0);
            rlEnableTexture(s.atlas.id);
            rlEnableVertexArray(s.vao);
            if (s.cells.empty() || shadowPass==1) rlDrawVertexArrayInstanced(0, 6, (int)s.inst.size());
            else for (const Cell& cl : s.cells) {
                float dist = Vector2Distance({ cl.x, cl.z }, { pos.x, pos.z });
                if (cl.count == 0 || dist > s.maxDist + 48) continue;
                if (fabsf(pitch)<0.6f && dist>110){
                    float dx=cl.x-pos.x, dz=cl.z-pos.z;
                    float ahead=dx*sinf(yaw)+dz*cosf(yaw);
                    float side=dx*cosf(yaw)-dz*sinf(yaw);
                    float tanHalf=0.57735027f*(float)GetScreenWidth()/std::max(GetScreenHeight(),1)/cosf(pitch);
                    float margin=48.0f*sqrtf(1.0f+tanHalf*tanHalf);
                    if(ahead<0.0f || fabsf(side)>ahead*tanHalf+margin) continue;
                }
                float density = 1.0f - Clamp((dist - 170.0f) / (s.maxDist - 170.0f), 0.0f, 1.0f);
                density = density * density * (3.0f - 2.0f * density);
                int count = (int)(cl.count * density);
                if (count == 0) continue;
                rlEnableVertexBuffer(s.vbo);
                rlSetVertexAttribute(0, 4, RL_FLOAT, false, 0, cl.first * (int)sizeof(Vector4));
                rlDrawVertexArrayInstanced(0, 6, count);
            }
        }
        rlDisableVertexArray();
        rlDisableTexture();
        rlDisableShader();
    };

    // One-time pass: every plant's sun-facing silhouette, flattened into a top-down shadow map
    const int SHADOW = 8192;
    int shadowSlot = 15;
    int grassSlot=12;
    float grassTileSize=2.0f*grass[0].radius*grass[0].scale;
    RenderTexture2D smap{};
    smap.id = rlLoadFramebuffer();
    smap.texture.width = smap.texture.height = SHADOW;
    unsigned smapDepth = rlLoadTextureDepth(SHADOW, SHADOW, false);
    rlFramebufferAttach(smap.id, smapDepth, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
    BeginTextureMode(smap);
    ClearBackground(BLACK);
    rlDisableBackfaceCulling();
    rlEnableDepthTest();                 // keeps the caster nearest the sun
    drawFoliage(1);
    EndTextureMode();
    rlDisableDepthTest();
    SetShaderValue(groundSh,locGroundAtlas,&grassSlot,SHADER_UNIFORM_INT);
    SetShaderValue(groundSh,locGroundTile,&grassTileSize,SHADER_UNIFORM_FLOAT);
    rlActiveTextureSlot(grassSlot);
    rlEnableTexture(grass[0].atlas.id);
    rlActiveTextureSlot(0);
    SetShaderValue(groundSh, locGroundShadow, &shadowSlot, SHADER_UNIFORM_INT);
    SetShaderValue(treeSh, locTreeShadowTex, &shadowSlot, SHADER_UNIFORM_INT);
    SetShaderValue(nearSh,locNearShadow,&shadowSlot,SHADER_UNIFORM_INT);
    int selfSlot=13;
    SetShaderValue(nearSh,locNearSelfShadow,&selfSlot,SHADER_UNIFORM_INT);
    rlActiveTextureSlot(shadowSlot);
    rlEnableTexture(smapDepth);
    rlActiveTextureSlot(0);

    struct FlockBird { Vector3 pos,vel; float speed,phase; } flock[11]={};
    bool birdsActive=false; float birdsWait=(float)GetRandomValue(9,20), birdsElapsed=0;
    Vector3 birdsCenter={0,0,0}, birdsDir={1,0,0}, birdsSide={0,0,1}, birdsBaseDir={1,0,0}, birdsBaseSide={0,0,1};
    float previousFootSin=0.0f;
    float footstepCooldown=0.0f;
    SetTraceLogLevel(LOG_WARNING);       // per-frame mipmap messages would flood the console
    while (!WindowShouldClose()) {
        if(IsKeyPressed(KEY_F3)) showGpuProfile=!showGpuProfile;
        int gpuSlot=gpuFrame%3; bool gpuRecord[6];
        for(int i=0;i<6;i++){
            gpuRecord[i]=showGpuProfile&&gpuTimerSupported;
            if(gpuRecord[i]&&gpuPending[i][gpuSlot]){
                int available=0; gpuGet(gpuQueries[i][gpuSlot],0x8867,&available);
                if(available){ unsigned long long ns=0; gpuGet64(gpuQueries[i][gpuSlot],0x8866,&ns); gpuMs[i]=ns*1e-6f; gpuPending[i][gpuSlot]=false; }
                else gpuRecord[i]=false;
            }
        }
        auto beginGpu=[&](int pass){if(gpuRecord[pass]) gpuBegin(0x88BF,gpuQueries[pass][gpuSlot]);};
        auto endGpu=[&](int pass){if(gpuRecord[pass]){gpuEnd(0x88BF); gpuPending[pass][gpuSlot]=true;}};
        float dt = GetFrameTime();
        if (locked && (IsKeyPressed(KEY_ESCAPE) || !IsWindowFocused())) { EnableCursor(); locked = false; }
        else if (!locked && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) { DisableCursor(); locked = true; skip = 2; }
        Vector2 md = GetMouseDelta();
        if (!locked || skip > 0) md = { 0, 0 };
        if (skip > 0) skip--;
        if (!IsMouseButtonDown(MOUSE_BUTTON_MIDDLE)) {
            yaw -= md.x * 0.0025f;
            pitch = Clamp(pitch - md.y * 0.0025f, -1.55f, 1.55f);
        }
        float simDt=Clamp(dt,0.0f,0.05f);
        updateAmbient(simDt);
        double timeNow=GetTime();
        bool jumpPressed=false;
        if (IsKeyPressed(KEY_SPACE)) {
            if (timeNow-lastSpace < 0.28) {
                flying=!flying;
                lastSpace=-10;
                verticalSpeed=0;
                walkVelocity={0,0,0};
                landingShake=0;
                previousBobCos=cosf(bobPhase*2.0f);
                if (!flying) {
                    float floorY=ground(pos.x,pos.z)+eyeHeight;
                    grounded=pos.y<=floorY+0.08f;
                    pos.y=std::max(pos.y,floorY);
                }
            } else {
                lastSpace=timeNow;
                jumpPressed=true;
            }
        }
        Vector3 f = { cosf(pitch) * sinf(yaw), sinf(pitch), cosf(pitch) * cosf(yaw) };
        Vector3 right = { -cosf(yaw), 0, sinf(yaw) };
        Vector3 up = Vector3CrossProduct(right, f);
        int forwardInput=IsKeyDown(KEY_W)-IsKeyDown(KEY_S);
        int sideInput=IsKeyDown(KEY_D)-IsKeyDown(KEY_A);
        bool sprint=IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
        auto move = [&](Vector3 d, float a) { pos = Vector3Add(pos, Vector3Scale(d, a)); };
        float moving=0;
        if (flying) {
            speed=Clamp(speed*powf(1.2f,GetMouseWheelMove()),5,400);
            float step=speed*simDt*(sprint ? 4.0f : 1.0f);
            move(f,forwardInput*step);
            move(right,sideInput*step);
            move({0,1,0},(IsKeyDown(KEY_SPACE)-(IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL)))*step);
            if (IsMouseButtonDown(MOUSE_BUTTON_MIDDLE)) {
                move(right,-md.x*0.2f); move(up,md.y*0.2f);
            }
            pos.y=std::max(pos.y,ground(pos.x,pos.z)+0.03f);
        } else {
            Vector3 forward={sinf(yaw),0,cosf(yaw)};
            Vector3 wish=Vector3Add(Vector3Scale(forward,(float)forwardInput),Vector3Scale(right,(float)sideInput));
            if (Vector3LengthSqr(wish)>1.0f) wish=Vector3Normalize(wish);
            wish=Vector3Scale(wish,sprint ? 9.0f : 5.3f);
            walkVelocity=Vector3Lerp(walkVelocity,wish,1.0f-expf(-simDt*12.0f));
            Vector3 next=Vector3Add(pos,Vector3Scale(walkVelocity,simDt));
            next.x=Clamp(next.x,-WORLD/2+2,WORLD/2-2);
            next.z=Clamp(next.z,-WORLD/2+2,WORLD/2-2);
            // Only the tapered trunk blocks a walking player. Flight bypasses this block.
            for (Species& trees : sp) {
                float co=cosf(trees.turn), si=sinf(trees.turn);
                Vector2 offset={co*trunkOffset.x+si*trunkOffset.y,
                                -si*trunkOffset.x+co*trunkOffset.y};
                for (const Vector4& tree : trees.inst) {
                    float baseX=tree.x+offset.x*tree.w, baseZ=tree.z+offset.y*tree.w;
                    float feet=next.y-eyeHeight;
                    float top=tree.y+trunkHeightLocal*tree.w;
                    if(next.y<=tree.y || feet>=top) continue;
                    float h=Clamp((feet+0.8f-tree.y)/std::max(trunkHeightLocal*tree.w,0.001f),0,1);
                    float radius=0.32f+trunkRadiusLocal*tree.w*(1.0f-0.45f*h);
                    float dx=next.x-baseX, dz=next.z-baseZ;
                    float dist2=dx*dx+dz*dz;
                    if(dist2<radius*radius){
                        if(dist2>0.0001f){
                            float k=radius/sqrtf(dist2);
                            next.x=baseX+dx*k; next.z=baseZ+dz*k;
                        } else next.x=baseX+radius;
                    }
                }
            }
            pos.x=next.x; pos.z=next.z;
            bool wasGrounded=grounded;
            bool jumped=jumpPressed && grounded;
            if (jumped) {
                verticalSpeed=7.1f;
                grounded=false;
            }
            verticalSpeed-=20.0f*simDt;
            pos.y+=verticalSpeed*simDt;
            float floorY=ground(pos.x,pos.z)+eyeHeight;
            // Follow descending slopes while walking, avoiding repeated landings.
            bool followSlope=wasGrounded && !jumped && pos.y-floorY<0.60f;
            if (pos.y<=floorY || followSlope) {
                if (!wasGrounded && verticalSpeed < -3.0f)
                    landingShake=Clamp(-verticalSpeed*0.014f,0.0f,0.15f);
                pos.y=floorY; verticalSpeed=0; grounded=true;
            } else grounded=false;
            moving=grounded ? Clamp(Vector3Length(walkVelocity)/5.3f,0,1.25f) : 0;
        }
        bobAmount=Lerp(bobAmount,moving,1.0f-expf(-simDt*10.0f));
        bobPhase+=simDt*10.5f*Clamp(bobAmount,0.0f,1.25f);
        float currentFootSin=sinf(bobPhase*2.0f);
        float currentBobCos=cosf(bobPhase*2.0f);
        previousBobCos=currentBobCos;
        landingShake*=expf(-simDt*10.0f);
        float bobY=sinf(bobPhase*2.0f)*0.055f*bobAmount;
        float bobX=sinf(bobPhase)*0.065f*bobAmount;
        // Smooth terrain height changes for the view without changing collision.
        if (flying || !grounded) visualEyeY=pos.y;
        else visualEyeY+= (pos.y-visualEyeY)*(1.0f-expf(-simDt*14.0f));
        visualEyeY=Clamp(visualEyeY,pos.y-0.12f,pos.y+0.12f);
        Vector3 eye=Vector3Add({pos.x,visualEyeY,pos.z},
                      Vector3Add(Vector3Scale(right,bobX),{0,bobY-landingShake,0}));
        float viewYaw=yaw+sinf(bobPhase)*0.0045f*bobAmount;
        float viewPitch=pitch+cosf(bobPhase*2.0f)*0.0065f*bobAmount-landingShake*0.12f;
        f={cosf(viewPitch)*sinf(viewYaw),sinf(viewPitch),cosf(viewPitch)*cosf(viewYaw)};
        right={-cosf(viewYaw),0,sinf(viewYaw)};
        up=Vector3CrossProduct(right,f);
        float viewRoll=sinf(bobPhase)*0.014f*bobAmount;
        Camera3D cam = { eye, Vector3Add(eye,f), Vector3RotateByAxisAngle(up,f,viewRoll), 60, CAMERA_PERSPECTIVE };
        Vector3 flatForward={sinf(viewYaw),0,cosf(viewYaw)};
        footstepCooldown=std::max(0.0f,footstepCooldown-simDt);
        if (!flying && grounded && moving>0.15f) {
            if (previousFootSin>0.0f && currentFootSin<=0.0f
                && footstepCooldown<=0.0f && footstepLoaded) {
                int variation=GetRandomValue(0,3);
                SetSoundPitch(footstepSounds[variation],
                    0.96f+(float)GetRandomValue(0,16)*0.01f);
                SetSoundVolume(footstepSounds[variation],
                    sprint ? 0.26f : 0.20f);
                PlaySound(footstepSounds[variation]);
                footstepCooldown=sprint ? 0.30f : 0.40f;
            }
        } else {
            previousFootSin=currentFootSin;
        }
        if (!flying && grounded && moving>0.15f)
            previousFootSin=currentFootSin;
        if(!birdsActive){
            birdsWait-=simDt;
            if(birdsWait<=0){
                float heading=(float)GetRandomValue(-150,150)*0.1f*DEG2RAD;
                birdsDir=Vector3Normalize(Vector3Add(Vector3Scale(flatForward,cosf(heading)),Vector3Scale(right,sinf(heading))));
                birdsSide={-birdsDir.z,0,birdsDir.x};
                birdsBaseDir=birdsDir; birdsBaseSide=birdsSide;
                birdsCenter=Vector3Add(eye,Vector3Subtract(Vector3Scale(flatForward,7.0f),Vector3Scale(birdsDir,44.0f)));
                birdsCenter.y=ground(birdsCenter.x,birdsCenter.z)+24.0f;
                for(int i=0;i<11;i++){
                    int row=(i+1)/2, side=(i%2==1)?-1:1;
                    Vector3 offset={0,0,0};
                    if(i>0) offset=Vector3Add(Vector3Scale(birdsDir,-row*3.1f),Vector3Scale(birdsSide,(float)side*row*2.5f));
                    flock[i].pos=Vector3Add(birdsCenter,offset);
                    flock[i].pos.y=ground(flock[i].pos.x,flock[i].pos.z)+24.0f;
                    flock[i].speed=28.0f+(float)GetRandomValue(0,40)*0.1f;
                    flock[i].vel=Vector3Scale(birdsDir,flock[i].speed);
                    flock[i].phase=(float)GetRandomValue(0,628)*0.01f;
                }
                birdsElapsed=0; birdsActive=true;
            }
        }
        if(birdsActive){
            birdsElapsed+=simDt;
            float turn=sinf(birdsElapsed*0.62f)*0.13f;
            Vector3 flowDir=Vector3Normalize(Vector3Add(Vector3Add(birdsBaseDir,Vector3Scale(birdsBaseSide,turn)),{0,0.025f*sinf(birdsElapsed*0.41f),0}));
            birdsDir=Vector3Normalize(Vector3Lerp(birdsDir,flowDir,Clamp(simDt*1.4f,0.0f,1.0f)));
            birdsSide={-birdsDir.z,0,birdsDir.x};
            birdsCenter=Vector3Add(birdsCenter,Vector3Scale(birdsDir,30.0f*simDt));
            birdsCenter.y=ground(birdsCenter.x,birdsCenter.z)+24.0f+sinf(birdsElapsed*0.45f)*2.0f;
            Vector3 nextVel[11];
            for(int i=0;i<11;i++){
                int row=(i+1)/2, side=(i%2==1)?-1:1;
                Vector3 target=birdsCenter;
                if(i>0) target=Vector3Add(birdsCenter,Vector3Add(Vector3Scale(birdsDir,-row*3.1f),Vector3Scale(birdsSide,(float)side*row*2.5f)));
                target.y=ground(target.x,target.z)+24.0f+sinf(birdsElapsed*0.45f)*2.0f;
                Vector3 separation={0,0,0}, alignment={0,0,0}; int neighbors=0;
                for(int j=0;j<11;j++) if(j!=i){
                    Vector3 away=Vector3Subtract(flock[i].pos,flock[j].pos);
                    float d2=Vector3LengthSqr(away);
                    if(d2<16.0f){ separation=Vector3Add(separation,Vector3Scale(away,1.0f/std::max(d2,0.25f))); alignment=Vector3Add(alignment,flock[j].vel); neighbors++; }
                }
                if(neighbors>0) alignment=Vector3Scale(alignment,1.0f/neighbors);
                Vector3 desired=Vector3Scale(birdsDir,flock[i].speed);
                Vector3 steer=Vector3Add(Vector3Scale(Vector3Subtract(target,flock[i].pos),0.72f),Vector3Scale(separation,2.4f));
                if(neighbors>0) steer=Vector3Add(steer,Vector3Scale(Vector3Subtract(alignment,flock[i].vel),0.22f));
                Vector3 look=Vector3Add(flock[i].pos,Vector3Scale(flock[i].vel,2.0f));
                float safeY=std::max(ground(flock[i].pos.x,flock[i].pos.z)+20.0f,ground(look.x,look.z)+30.0f);
                float predictedY=flock[i].pos.y+flock[i].vel.y*2.0f;
                if(predictedY<safeY) steer.y+=Clamp((safeY-predictedY)*3.2f,0.0f,55.0f)-std::min(flock[i].vel.y,0.0f)*1.2f;
                Vector3 velocity=Vector3Add(flock[i].vel,Vector3Scale(Vector3Add(Vector3Subtract(desired,flock[i].vel),steer),Clamp(simDt*1.5f,0.0f,1.0f)));
                float maxSpeed=flock[i].speed*1.22f, speedNow=Vector3Length(velocity);
                if(speedNow>maxSpeed) velocity=Vector3Scale(velocity,maxSpeed/speedNow);
                nextVel[i]=velocity;
            }
            for(int i=0;i<11;i++){flock[i].vel=nextVel[i]; flock[i].pos=Vector3Add(flock[i].pos,Vector3Scale(flock[i].vel,simDt));}
            if(birdsElapsed>10.0f){birdsActive=false; birdsWait=(float)GetRandomValue(24,48);}
        }
        int W=GetRenderWidth(), H=GetRenderHeight();
        if (frame.texture.width!=W || frame.texture.height!=H) {
            if (frame.id) { UnloadRenderTexture(frame); UnloadRenderTexture(half); }
            const int fmt=PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
            frame.id=rlLoadFramebuffer();
            frame.texture={rlLoadTexture(nullptr,W,H,fmt,1),W,H,1,fmt};
            frame.depth={rlLoadTextureDepth(W,H,false),W,H,1,0};
            rlFramebufferAttach(frame.id,frame.texture.id,RL_ATTACHMENT_COLOR_CHANNEL0,RL_ATTACHMENT_TEXTURE2D,0);
            rlFramebufferAttach(frame.id,frame.depth.id,RL_ATTACHMENT_DEPTH,RL_ATTACHMENT_TEXTURE2D,0);
            half=LoadRenderTexture(std::max(W/2,1),std::max(H/2,1));
            SetTextureFilter(frame.texture,TEXTURE_FILTER_BILINEAR);
            SetTextureWrap(frame.texture,TEXTURE_WRAP_CLAMP);
            SetTextureWrap(half.texture,TEXTURE_WRAP_CLAMP);
            GenTextureMipmaps(&half.texture);
            SetTextureFilter(half.texture,TEXTURE_FILTER_TRILINEAR);
            haveHistory=false;
        }
        Matrix view=MatrixLookAt(eye,Vector3Add(eye,f),cam.up);
        Matrix proj=MatrixPerspective(60*DEG2RAD,(double)W/std::max(H,1),0.1,3000);
        Matrix currentVP=MatrixMultiply(view,proj);

        bool valid=haveHistory && dt<0.15f && Vector3Distance(pos,previousPos)<80.0f
                   && Vector3DotProduct(f,previousForward)>0.70f;
        BeginDrawing();
        BeginTextureMode(frame);
        ClearBackground({ 158, 191, 224, 255 });
        Vector3 camRight = Vector3Normalize(Vector3CrossProduct(f, cam.up));
        Vector2 res = { (float)GetRenderWidth(), (float)GetRenderHeight() };
        float now = (float)GetTime();
        SetShaderValue(sky, locSkyCloudCam, &eye, SHADER_UNIFORM_VEC3);
        SetShaderValue(sky, locSkyFwd, &f, SHADER_UNIFORM_VEC3);
        SetShaderValue(sky, locSkyRight, &camRight, SHADER_UNIFORM_VEC3);
        SetShaderValue(sky, locSkyUp, &cam.up, SHADER_UNIFORM_VEC3);
        SetShaderValue(sky, locSkyRes, &res, SHADER_UNIFORM_VEC2);
        SetShaderValue(sky, locSkyTime, &now, SHADER_UNIFORM_FLOAT);
        beginGpu(0);
        BeginShaderMode(sky);
        DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), WHITE);
        EndShaderMode();
        endGpu(0);
        BeginMode3D(cam);
        rlSetMatrixProjection(MatrixPerspective(60 * DEG2RAD, (double)GetScreenWidth() / std::max(GetScreenHeight(), 1), 0.1,3000));
        rlDisableBackfaceCulling();
        beginGpu(1);
        SetShaderValue(groundSh, locGroundCam, &pos, SHADER_UNIFORM_VEC3);
        SetShaderValue(groundSh, locGroundTime, &now, SHADER_UNIFORM_FLOAT);
        SetShaderValue(nearSh, locNearTime, &now, SHADER_UNIFORM_FLOAT);
        DrawMesh(terrain, groundMat, MatrixIdentity());
        endGpu(1);

        rlDrawRenderBatchActive();
        rlEnableDepthMask();
        rlColorMask(false,false,false,false);
        beginGpu(2);
        drawFoliage(2);
        endGpu(2);
        rlColorMask(true,true,true,true);
        rlDisableDepthMask();
        beginGpu(3);
        drawFoliage(0);
        endGpu(3);
        rlEnableDepthMask();
        // Draw nearby plants as meshes at their original placement and scale.
        auto drawNearPlant=[&](Model& model,BoundingBox bounds,Species& s,const Vector4& inst,bool isGrass){
            float yStretch=1.0f;
            if (!isGrass) {
                unsigned hx=(unsigned)((int)floorf(inst.x*2.0f)+2048);
                unsigned hz=(unsigned)((int)floorf(inst.z*2.0f)+2048);
                unsigned hh=hx*374761393u+hz*668265263u;
                hh=(hh^(hh>>13))*1274126177u; hh^=hh>>16;
                yStretch=Lerp(0.93f,1.07f,(hh&1023)/1023.0f);
            }
            Vector3 c=Vector3Add({inst.x,inst.y,inst.z},{0,s.centerH*inst.w*yStretch,0});
            float dx=eye.x-c.x, dy=eye.y-c.y, dz=eye.z-c.z;
            float nearLimit=s.nearDist*1.25f;
            if(dx*dx+dy*dy+dz*dz>=nearLimit*nearLimit) return;
            float dist=sqrtf(dx*dx+dy*dy+dz*dz);
            float farWeight=Clamp((dist-s.nearDist*0.75f)/(s.nearDist*0.5f),0,1);
            farWeight=farWeight*farWeight*(3.0f-2.0f*farWeight);
            SetShaderValue(nearSh,locNearFarWeight,&farWeight,SHADER_UNIFORM_FLOAT);
            float casterDepth=Vector3DotProduct(c,Vector3Normalize({0.4f,0.8f,0.3f}));
            SetShaderValue(nearSh,locNearCasterDepth,&casterDepth,SHADER_UNIFORM_FLOAT);
            SetShaderValueMatrix(nearSh,locNearLightVP,s.lightVP);
            rlActiveTextureSlot(selfSlot);
            rlEnableTexture(s.selfDepth);
            rlActiveTextureSlot(0);
            Vector3 pivot={ (bounds.min.x+bounds.max.x)*0.5f*inst.w,
                            bounds.min.y*inst.w*yStretch, (bounds.min.z+bounds.max.z)*0.5f*inst.w };
            pivot=Vector3RotateByAxisAngle(pivot,{0,1,0},s.turn);
            Vector3 at=Vector3Subtract({inst.x,inst.y,inst.z},pivot);
            int grassFlag=isGrass ? 1 : 0;
            Vector2 span={bounds.min.y,bounds.max.y};
            SetShaderValue(nearSh,locNearCam,&eye,SHADER_UNIFORM_VEC3);
            SetShaderValue(nearSh,locNearIsGrass,&grassFlag,SHADER_UNIFORM_INT);
            SetShaderValue(nearSh,locNearSpan,&span,SHADER_UNIFORM_VEC2);
            DrawModelEx(model,at,{0,1,0},s.turn*RAD2DEG,{inst.w,inst.w*yStretch,inst.w},WHITE);
        };
        beginGpu(4);
        for (Species& s : sp) for (const Vector4& inst : s.inst)
            drawNearPlant(nearTree,treeBounds,s,inst,false);
        for (Species& s : grass) for (const Cell& cell : s.cells) {
            if (Vector2Distance({cell.x,cell.z},{pos.x,pos.z})>s.nearDist+48.0f) continue;
            for (int i=cell.first;i<cell.first+cell.count;i++)
                drawNearPlant(nearGrass,grassBounds,s,s.inst[i],true);
        }
        if(birdsActive){
            float fadeT=Clamp((Vector3Distance(eye,birdsCenter)-180.0f)/240.0f,0.0f,1.0f);
            float fade=1.0f-fadeT*fadeT*(3.0f-2.0f*fadeT);
            unsigned char alpha=(unsigned char)(fade*255.0f);
            auto drawBird=[&](Vector3 p,Vector3 forward,float phase,float opacity){
                unsigned char a=(unsigned char)(alpha*opacity);
                Color birdColor={8,10,12,a};
                Color wingColor={13,15,16,a};
                Vector3 head=Vector3Add(p,Vector3Scale(forward,0.34f));
                DrawSphereEx(p,0.13f,7,8,birdColor);
                DrawSphereEx(head,0.09f,6,7,birdColor);
                Vector3 beak=Vector3Add(head,Vector3Scale(forward,0.13f));
                DrawTriangle3D(head,Vector3Add(beak,Vector3Scale(birdsSide,0.035f)),Vector3Subtract(beak,Vector3Scale(birdsSide,0.035f)),birdColor);
                float bank=sinf(birdsElapsed*0.62f+phase*0.15f)*0.10f;
                for(int sign : {-1,1}){
                    float side=(float)sign;
                    Vector3 shoulder=Vector3Add(p,Vector3Scale(forward,0.04f));
                    Vector3 elbow=Vector3Add(Vector3Add(shoulder,Vector3Scale(birdsSide,side*0.48f)),{0,0.08f+side*bank*0.35f,0});
                    Vector3 tip=Vector3Add(Vector3Add(shoulder,Vector3Scale(birdsSide,side*1.08f)),Vector3Add(Vector3Scale(forward,0.12f),{0,0.20f+side*bank,0}));
                    Vector3 rear=Vector3Add(Vector3Add(shoulder,Vector3Scale(birdsSide,side*0.66f)),Vector3Add(Vector3Scale(forward,-0.38f),{0,0.10f+side*bank*0.5f,0}));
                    DrawTriangle3D(shoulder,elbow,tip,wingColor);
                    DrawTriangle3D(shoulder,tip,rear,birdColor);
                    for(int feather=0;feather<3;feather++){
                        float t=(float)feather/3.0f;
                        Vector3 a=Vector3Lerp(elbow,tip,t);
                        Vector3 b=Vector3Lerp(elbow,tip,t+0.24f);
                        Vector3 c=Vector3Add(b,Vector3Add(Vector3Scale(forward,-0.28f),{0,0.04f+side*bank*0.4f,0}));
                        DrawTriangle3D(a,b,c,birdColor);
                    }
                }
                Vector3 tail=Vector3Subtract(p,Vector3Scale(forward,0.10f));
                for(int feather=-1;feather<=1;feather++){
                    Vector3 a=Vector3Add(tail,Vector3Scale(birdsSide,feather*0.045f));
                    Vector3 b=Vector3Subtract(tail,Vector3Scale(forward,0.31f));
                    Vector3 c=Vector3Add(b,Vector3Scale(birdsSide,feather*0.09f));
                    DrawTriangle3D(a,b,c,birdColor);
                }
            };
            for(int i=0;i<11;i++){
                Vector3 p=flock[i].pos;
                Vector3 forward=Vector3Normalize(flock[i].vel);
                drawBird(Vector3Subtract(p,Vector3Scale(flock[i].vel,0.055f)),forward,flock[i].phase,0.06f);
                drawBird(Vector3Subtract(p,Vector3Scale(flock[i].vel,0.028f)),forward,flock[i].phase,0.12f);
                drawBird(p,forward,flock[i].phase,1.0f);
            }
        }
        endGpu(4);
        EndMode3D();

        EndTextureMode();

        beginGpu(5);
        Vector2 halfRes = { (float)half.texture.width, (float)half.texture.height };
        BeginTextureMode(half);
        BeginShaderMode(bright);
        SetShaderValue(bright, locBrightRes, &halfRes, SHADER_UNIFORM_VEC2);
        SetShaderValueTexture(bright, locBrightScene, frame.texture);
        DrawRectangle(0, 0, half.texture.width, half.texture.height, WHITE);
        EndShaderMode();
        EndTextureMode();
        GenTextureMipmaps(&half.texture);

        Vector3 sunDir = Vector3Normalize({ 0.4f, 0.8f, 0.3f });
        float ahead = Vector3DotProduct(sunDir, f), sunFront = ahead > 0.05f ? 1.0f : 0.0f;
        float z = std::max(ahead, 0.05f) * 0.57735f;
        Vector2 sunUV = { 0.5f + 0.5f * Vector3DotProduct(sunDir, camRight) / (z * res.x / res.y),
                          0.5f + 0.5f * Vector3DotProduct(sunDir, cam.up) / z };
        BeginShaderMode(post);
        SetShaderValue(post, locPostRes, &res, SHADER_UNIFORM_VEC2);
        SetShaderValue(post, locPostSunUV, &sunUV, SHADER_UNIFORM_VEC2);
        SetShaderValue(post, locPostSunFront, &sunFront, SHADER_UNIFORM_FLOAT);
        int useBlur=valid ? 1 : 0;
        SetShaderValue(post,locPostMotionBlur,&useBlur,SHADER_UNIFORM_INT);
        SetShaderValue(post,locPostCameraPos,&eye,SHADER_UNIFORM_VEC3);
        SetShaderValue(post,locPostCameraForward,&f,SHADER_UNIFORM_VEC3);
        SetShaderValue(post,locPostCameraRight,&camRight,SHADER_UNIFORM_VEC3);
        SetShaderValue(post,locPostCameraUp,&cam.up,SHADER_UNIFORM_VEC3);
        SetShaderValueMatrix(post,locPostPreviousVP,previousVP);
        Texture2D depthTexture=frame.depth;
        SetShaderValueTexture(post,locPostSceneDepth,depthTexture);
        SetShaderValueTexture(post, locPostScene, frame.texture);
        SetShaderValueTexture(post, locPostBloom, half.texture);
        DrawRectangle(0, 0, GetScreenWidth(), GetScreenHeight(), WHITE);
        EndShaderMode();
        endGpu(5);
        if(showGpuProfile){
            if(gpuTimerSupported) DrawText(TextFormat("GPU ms sky %.1f ground %.1f depth %.1f foliage %.1f near %.1f post %.1f (F3)",gpuMs[0],gpuMs[1],gpuMs[2],gpuMs[3],gpuMs[4],gpuMs[5]),10,56,16,BLACK);
            else DrawText("GPU timer queries unavailable (F3)",10,56,16,BLACK);
        }
        DrawText(TextFormat("FPS %d | trees %d | %s", GetFPS(), (int)(sp[0].inst.size() + sp[1].inst.size() + sp[2].inst.size()), flying ? "Flying" : (grounded ? "Walking" : "Airborne")), 10, 10, 20, BLACK);
        DrawText("WASD move | Space jump / double Space fly | Shift sprint | Flight Space up / Ctrl down, Shift fast, wheel speed | Esc mouse", 10, 34, 18, BLACK);
        EndDrawing();
        previousVP=currentVP;
        previousPos=pos;
        previousForward=f;
        haveHistory=true;
        gpuFrame++;
    }

    for (auto& s : sp) UnloadTexture(s.atlas);
    for (auto& s : grass) UnloadTexture(s.atlas);
    for (auto& s : flowers) UnloadTexture(s.atlas);
    for (Species* ptr : all) { Species& s = *ptr; rlUnloadVertexArray(s.vao); rlUnloadVertexBuffer(s.vbo); }
    rlUnloadFramebuffer(smap.id);        // also frees the depth texture
    UnloadMesh(terrain);
    UnloadShader(sky);
    UnloadShader(bright); UnloadShader(post);
    UnloadRenderTexture(frame); UnloadRenderTexture(half);
    for(auto& s : sp) rlUnloadFramebuffer(s.selfFbo);
    for(auto& s : grass) rlUnloadFramebuffer(s.selfFbo);
    for (int i=0;i<nearTree.materialCount;i++) nearTree.materials[i].shader.id=rlGetShaderIdDefault();
    for (int i=0;i<nearGrass.materialCount;i++) nearGrass.materials[i].shader.id=rlGetShaderIdDefault();
    UnloadModel(nearTree); UnloadModel(nearGrass);
    UnloadShader(nearSh);
    UnloadShader(capture); UnloadShader(treeSh);
    UnloadMaterial(groundMat);           // also unloads groundSh
    if (ambientLoaded) {
        UnloadMusicStream(ambientMusic[0]);
        UnloadMusicStream(ambientMusic[1]);
    }
    if (footstepLoaded) {
        for (Sound& sound : footstepSounds) UnloadSound(sound);
    }
    CloseAudioDevice();
    CloseWindow();
    return 0;
}
