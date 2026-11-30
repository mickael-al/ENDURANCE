#version 450 core
#ifndef ENDURANCE_TRAIL_SUBDIVISIONS
#define ENDURANCE_TRAIL_SUBDIVISIONS 4
#endif

layout(std430,binding=0) readonly buffer UniformBufferCamera
{ vec3 camPos; mat4 view; mat4 invView; mat4 proj; } ubc;
struct TrailPoint { vec4 positionAge; vec4 rightStrength; vec4 upDistance; vec4 connection; };
layout(std430,binding=6) readonly buffer SpeedTrailData { TrailPoint points[]; };
uniform vec3 uTrailAnchor;
#ifdef GE_CAMERA_RELATIVE
uniform vec3 uTrailAnchorRelative;
#endif
uniform vec4 uTrailSettings; // lifetime, max length, filament width, HDR intensity
uniform float uTrailTime;
uniform int uTrailPointCount;
uniform vec2 uEnvironmentInvResolution;
out VS_OUT
{
    float side;
    float envelope;
    float widthCoverage;
    vec3 worldPosition;
    vec3 centerPosition;
    float viewDepth;
    float cameraDistance;
    flat float connected;
} vs_out;

vec3 safeUnit(vec3 value,vec3 fallback)
{ return dot(value,value)>1e-10?normalize(value):fallback; }
vec3 limitedTangent(vec3 tangent,float limit)
{ return tangent*min(1.0,limit/max(length(tangent),.00001)); }

void main()
{
    const int verticesPerSpan=2*(ENDURANCE_TRAIL_SUBDIVISIONS+1)+2;
    int span=min(gl_VertexID/verticesPerSpan,max(uTrailPointCount-2,0));
    int vertex=clamp(gl_VertexID%verticesPerSpan-1,0,2*(ENDURANCE_TRAIL_SUBDIVISIONS+1)-1);
    float t=float(vertex/2)/float(ENDURANCE_TRAIL_SUBDIVISIONS);
    float side=float(vertex%2)*2.0-1.0;
    TrailPoint a=points[span],b=points[span+1];
    vec3 p1=a.positionAge.xyz,p2=b.positionAge.xyz;
    vec3 p0=p1,p3=p2;
    if(span>0 && a.connection.w>.5) p0=points[span-1].positionAge.xyz;
    if(span+2<uTrailPointCount && points[span+2].connection.w>.5) p3=points[span+2].positionAge.xyz;
    float chord=length(p2-p1);
    vec3 m1=limitedTangent((p2-p0)*.5,chord*1.5);
    vec3 m2=limitedTangent((p3-p1)*.5,chord*1.5);
    float t2=t*t,t3=t2*t;
    vec3 local=(2.0*t3-3.0*t2+1.0)*p1+(t3-2.0*t2+t)*m1
        +(-2.0*t3+3.0*t2)*p2+(t3-t2)*m2;
    vec3 tangent=safeUnit((6.0*t2-6.0*t)*p1+(3.0*t2-4.0*t+1.0)*m1
        +(-6.0*t2+6.0*t)*p2+(3.0*t2-2.0*t)*m2,vec3(0,0,1));
    vec3 right=safeUnit(mix(a.rightStrength.xyz,b.rightStrength.xyz,t),a.rightStrength.xyz);
    vec3 up=safeUnit(mix(a.upDistance.xyz,b.upDistance.xyz,t),a.upDistance.xyz);
    float age=mix(a.positionAge.w,b.positionAge.w,t);
    float behind=mix(a.upDistance.w,b.upDistance.w,t);
    float strength=mix(a.rightStrength.w,b.rightStrength.w,t);
    float strand=float(gl_InstanceID);
    float seed=fract(strand*.61803398875+.17);
    float lengthScale=mix(.24,.72,seed);
    // Two longer filaments hold the silhouette while short wisps come apart.
    if(gl_InstanceID<2) lengthScale=1.0-float(gl_InstanceID)*.07;
    float progress=max(age/max(uTrailSettings.x*lengthScale,.001),
        behind/max(uTrailSettings.y*lengthScale,.001));
    float tail=1.0-smoothstep(.04,1.0,progress);
    // Compress the authored waves with the trail, retaining their detail.
    // Expiry still uses the real age above, independently of this art clock.
    float motionAge=age*24.0/max(uTrailSettings.y,1.0);
    float phase=motionAge*(22.0+seed*8.0)+strand*2.39996323;
    float unfurl=smoothstep(0.0,.16,motionAge);
    float angle=strand*2.39996323;
    // Distinct origins distributed inside the cranium, without a pinched
    // funnel. The animated opaque head conceals their actual starts.
    float lateral=cos(angle)*(.065+.02*seed);
    float vertical=sin(angle)*(.045+.02*fract(seed*3.17));
    // Let waves travel along the wake even at constant speed. Different
    // strand rates and a counter-wave deform the shape without extra trig.
    // Rates stay multiples of 1/64 for the renderer's 64*2*pi clock wrap;
    // keep time outside the spatial phase's non-periodic 1.7/.83 factors.
    float flowRate=3.0+strand*(1.0/16.0);
    lateral+=unfurl*((.08+.07*seed)*sin(phase-uTrailTime*flowRate)
        +.035*sin(phase*1.7+uTrailTime*(flowRate+1.25)));
    vertical+=unfurl*(.08+.04*seed)*cos(phase*.83-uTrailTime*(flowRate*.75+.5));
    local+=right*lateral+up*vertical;
#ifdef GE_CAMERA_RELATIVE
    vec3 relative=local+uTrailAnchorRelative;
#else
    vec3 relative=local+(uTrailAnchor-ubc.camPos);
#endif
    vec3 widthAxis=cross(tangent,-relative);
    if(dot(widthAxis,widthAxis)<1e-8)
        widthAxis=cross(tangent,abs(tangent.y)<.9?vec3(0,1,0):vec3(0,0,1));
    widthAxis=normalize(widthAxis);
    vec3 viewCenter=mat3(ubc.view)*relative;
    float pixelSize=max(-viewCenter.z,0.0)*2.0*uEnvironmentInvResolution.y/max(abs(ubc.proj[1][1]),.001);
    float widthScale=gl_InstanceID<2?1.0:mix(.44,.76,seed);
    float authoredWidth=uTrailSettings.z*3.0*widthScale*(.08+.92*tail);
    float rasterWidth=max(authoredWidth,pixelSize*.8);
    vs_out.centerPosition=uTrailAnchor+local;
    local+=widthAxis*(side*rasterWidth);
#ifdef GE_CAMERA_RELATIVE
    vec3 viewPosition=mat3(ubc.view)*(local+uTrailAnchorRelative);
#else
    vec3 viewPosition=mat3(ubc.view)*(local+(uTrailAnchor-ubc.camPos));
#endif
    vs_out.side=side;
    vs_out.envelope=strength*tail*smoothstep(0.0,.10,behind)*(gl_InstanceID<2?1.0:.65+.2*seed)
        *smoothstep(.12,.45,length(relative));
    vs_out.widthCoverage=authoredWidth/max(rasterWidth,.00001);
    vs_out.worldPosition=uTrailAnchor+local;
    vs_out.viewDepth=-viewPosition.z;
    vs_out.cameraDistance=length(relative);
    vs_out.connected=b.connection.w*step(.00001,chord);
    gl_Position=ubc.proj*vec4(viewPosition,1);
}
