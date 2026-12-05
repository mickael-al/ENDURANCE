#version 450 core
#include "meteor_common.glsl"
uniform uint uOffset;
uniform int uPass; // 0: attenuating soot/dust; 1: emitted flash/ring/embers.
out VS_OUT
{
    vec2 uv;
    vec4 color;
    vec3 worldPosition;
    float viewDepth;
    float cameraDistance;
    flat float variation;
    flat float softDistance;
    flat uint kind;
} vs_out;
void main()
{
    gl_Position=vec4(2,2,2,1);
    vs_out.uv=vec2(0);vs_out.color=vec4(0);vs_out.worldPosition=vec3(0);
    vs_out.viewDepth=0;vs_out.cameraDistance=0;vs_out.variation=0;vs_out.softDistance=1;vs_out.kind=0u;
    uint id=uint(gl_VertexID)/6u;
    MeteorEffectRecord source=records[uOffset+uint(gl_InstanceID)];
    bool impact=source.seedKind.y!=0u;
    bool emissive=impact&&id<18u;
    if((uPass!=0)!=emissive||(!impact&&id>=8u))return;
    float age=source.positionAge.w,life=source.directionLife.w,diameter=source.windDiameter.w;
    float phase=clamp(age/life,0.0,1.0),timeScale=clamp(sqrt(diameter/80.0),.65,2.5),time=age/timeScale;
    uint seed=meteorHash(source.seedKind.x^meteorHash(id+1u));
    float variation=meteorRandom(seed),angle=meteorRandom(seed)*6.28318530718;
    float turn=meteorRandom(seed)*6.28318530718;
    if(impact && id>=18u)angle=(float(id-18u)+meteorRandom(seed)*.7)*6.28318530718/46.0;
    vec3 normal=meteorUnit(source.directionLife.xyz,vec3(0,1,0));
    vec3 right=meteorUnit(cross(normal,abs(normal.y)<.9?vec3(0,1,0):vec3(1,0,0)),vec3(1,0,0));
    vec3 forward=cross(normal,right),radial=right*cos(angle)+forward*sin(angle);
    vec3 local=vec3(0),color=vec3(.035,.032,.03);
    float radius=diameter*.2,alpha=0;
    uint kind=0u;
    if(!impact)
    {
        // Each knot retains its birth position. Its billows separate under
        // drag, buoyancy and integrated wind; no tether to the moving rock.
        local=radial*diameter*.19*sqrt(meteorRandom(seed));
        local+=normal*diameter*(meteorRandom(seed)-.5)*.8;
        local+=source.velocityStrength.xyz*(1.0-exp(-age*1.1))/1.1;
        local+=vec3(0,diameter*.075*age,0);
        local+=source.windDiameter.xyz*.65;
        float curl=diameter*.18*(1.0-exp(-age));
        local+=right*(sin(turn+age*.8)-sin(turn))*curl+forward*(cos(turn+age*.6)-cos(turn))*curl;
        radius=diameter*mix(.26,.95,1.0-exp(-age*.45))*mix(.65,1.05,variation);
        alpha=.26*(1.0-smoothstep(.35,1.0,phase))*smoothstep(0.0,.08,age);
        color=mix(vec3(.055,.042,.032),vec3(.025,.027,.03),smoothstep(0.0,.6,age));
    }
    else if(id==0u)
    {
        kind=1u;
        radius=diameter*(.28+3.4*(1.0-exp(-time*1.6)));
        alpha=(1.0-smoothstep(.015,.38,time))*.45;
        color=mix(vec3(2.2,.9,.16),vec3(.5,.08,.008),clamp(time*3.0,0.0,1.0));
        local=normal*diameter*.022;
    }
    else if(id==1u)
    {
        kind=2u;radius=diameter*(.45+.70*(1.0-exp(-time*4.0)));
        local=normal*radius*.35;
        alpha=exp(-time*5.0);
        color=vec3(4.0,2.6,1.15);
    }
    else if(id<18u)
    {
        kind=3u;
        vec3 launch=radial*mix(.8,2.2,variation)+normal*mix(.8,2.6,meteorRandom(seed));
        local=launch*diameter*.55*time+normal*(-diameter*.30*time*time);
        radius=diameter*mix(.007,.023,variation)*(1.0-smoothstep(1.0,3.8,time));
        alpha=(1.0-smoothstep(.7,3.8,time));
        color=mix(vec3(3.0,1.5,.25),vec3(1.2,.12,.01),clamp(time/3.0,0.0,1.0));
    }
    else if(id==18u)
    {
        // A ground-oriented dust front connects the discrete ejection
        // billows into one expanding circular shock rather than loose dots.
        kind=4u;radius=diameter*(.25+3.4*(1.0-exp(-time*1.6)));
        local=normal*diameter*.035;
        alpha=.62*(1.0-smoothstep(.35,4.5,time))*smoothstep(0.0,.04,age);
        color=vec3(.18,.15,.115);
    }
    else
    {
        bool column=id<35u;
        if(column)
        {
            // Different heights overlap all the way from ground to the
            // rising crown, keeping a solid billowing stem under the cloud.
            float level=float(id-19u)/15.0;
            local=radial*diameter*(.12+.18*level);
            local+=normal*diameter*(.12+time*.72)*level;
            local+=radial*sin(turn+time*.65)*diameter*.10;
            radius=diameter*mix(.30,.85,1.0-exp(-time*.9))*mix(.78,1.13,variation);
            alpha=mix(.58,.78,variation)*(1.0-smoothstep(.40,1.0,phase))*smoothstep(0.0,.025,age);
            color=mix(vec3(.032,.030,.028),vec3(.12,.10,.08),variation);
        }
        else
        {
            angle=(float(id-35u)+meteorRandom(seed)*.55)*6.28318530718/29.0;
            radial=right*cos(angle)+forward*sin(angle);
            float launchIntegral=(1.0-exp(-time*1.4))/1.4;
            local=radial*diameter*(.35+mix(2.4,2.9,variation)*launchIntegral);
            local+=normal*diameter*(.09+time*.10);
            local+=radial*sin(turn+time*.8)*diameter*.12*smoothstep(0.0,.5,time);
            radius=diameter*mix(.25,.95,1.0-exp(-time*.9))*mix(.8,1.15,variation);
            alpha=mix(.52,.72,variation)*(1.0-smoothstep(.30,1.0,phase))*smoothstep(0.0,.025,age);
            color=mix(vec3(.12,.095,.07),vec3(.31,.255,.19),variation);
        }
        local+=source.windDiameter.xyz*.45;
    }
    alpha*=source.velocityStrength.w;
    if(alpha<.0001||radius<=0)return;
    const vec2 corners[6]=vec2[6](vec2(-1,-1),vec2(1,-1),vec2(-1,1),vec2(-1,1),vec2(1,-1),vec2(1,1));
    vec2 corner=corners[gl_VertexID%6];
    vec3 centre=source.positionAge.xyz+local;
    vec3 viewCentre=mat3(ubc.view)*centre;
    float pixelRadius=max(-viewCentre.z,0.0)*uInvResolution.y/max(abs(ubc.proj[1][1]),.001);
    float rasterRadius=max(radius,pixelRadius*.7);
    alpha*=radius*radius/max(rasterRadius*rasterRadius,.0001);
    alpha*=smoothstep(radius*.12,radius*.7,length(centre));
    vec3 offset;
    if(kind==1u||kind==4u)offset=(right*corner.x+forward*corner.y)*rasterRadius;
    else
    {
        float rotation=turn+time*.08;
        mat2 spin=mat2(cos(rotation),sin(rotation),-sin(rotation),cos(rotation));
        offset=mat3(ubc.invView)*vec3(spin*corner*rasterRadius,0);
    }
    vec3 relative=centre+offset,viewPosition=mat3(ubc.view)*relative;
    vs_out.uv=corner;vs_out.color=vec4(color,alpha);vs_out.worldPosition=uWorldOrigin+relative;
    vs_out.viewDepth=-viewPosition.z;vs_out.cameraDistance=length(relative);
    vs_out.variation=variation;vs_out.softDistance=diameter*.05;vs_out.kind=kind;
    gl_Position=ubc.proj*vec4(viewPosition,1);
}
