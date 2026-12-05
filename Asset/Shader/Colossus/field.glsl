#ifndef ENDURANCE_COLOSSUS_FIELD_GLSL
#define ENDURANCE_COLOSSUS_FIELD_GLSL
#include "noise.glsl"

// Authoring-space units. Height normalization and skinning occur after surface
// extraction; all geology remains fixed in the undeformed model coordinates.
uniform uint uSeed;
uniform float uBaseRadius,uMountainHeight,uBaseThickness,uLegHeight;
uniform float uLegThickness,uLegInset,uLegSplay;
uniform float uStrataScale,uFractureStrength,uErosionStrength,uDetailStrength;
uniform int uNoiseOctaves;
uniform float uVoxelSize;
uniform vec3 uLegHip[6],uLegKnee[6],uLegAnkle[6],uLegSole[6];

float colSmoothMax(float a,float b,float width)
{
    float h=max(width-abs(a-b),0.0)/width;
    return max(a,b)+h*h*width*.25;
}
float colTerrace(float height,float stepHeight,float phase)
{
    float h=height/stepHeight+phase,level=floor(h),f=fract(h);
    return (level+smoothstep(.42,.58,f)-phase)*stepHeight;
}
float colCrag(vec2 p,vec2 center,vec2 extent,float angle,float crest)
{
    float c=cos(angle),s=sin(angle);
    vec2 q=mat2(c,s,-s,c)*(p-center)/extent;
    // Intersect inclined geological planes, with a short uneven crown. The
    // overlaid crags make one massif instead of a radially symmetric cone.
    float planes=max(max(abs(q.x),abs(q.y)),max(abs(q.x*.64+q.y*.77),abs(q.x*.84-q.y*.54)));
    float ridgeRoof=1.0-.43*abs(q.x)-.16*abs(q.y)+.07*q.y;
    float cliffFoot=(1.14-planes)*2.0;
    return max(0.0,min(ridgeRoof,cliffFoot))*crest;
}

// This expensive planar recipe is evaluated once per XZ column, not once for
// each of the 512 vertical samples. x=top, y=underside, z=rim distance,
// w=low-frequency geological warp. Only this file interprets the four values.
vec4 colossusColumn(vec2 xz)
{
    float radius=max(uBaseRadius,.01);
    vec2 p=xz/radius;
    vec2 shift=vec2(colRandom(uSeed^0x7131u),colRandom(uSeed^0x391du))*2.0-1.0;
    vec2 q=p+shift*2.73;
    vec2 warp=vec2(colFbm2(q*1.7,uSeed^0x5911u,3),colFbm2(q*1.7,uSeed^0x3713u,3));
    float geology=colFbm2(q*2.5,uSeed^0x871fu,4);
    float radial=length(p);
    float rimGeology=colFbm2(q*5.1,uSeed^0x519bu,3);
    float outline=max(.94,1.0+.38*colFbm2(q*2.7,uSeed^0x9817u,4)+.14*rimGeology);
    float rim=(outline-radial)*radius;

    // One connected mountain, assembled at the landform scale before noise.
    // A dominant eroded summit, a long secondary ridge and low outcrop shelves
    // avoid a conical hill or a row of unrelated pyramids on an animal's back.
    vec2 summit=shift*.12+vec2(-.04,.07);
    vec2 mountain=p+warp*.13-summit;
    float mainCrag=colCrag(mountain,vec2(-.10,.10),vec2(.44,.49),-.23,1.0);
    float ridge=colCrag(mountain,vec2(.11,.18),vec2(.57,.26),-.43,.72);
    float shelf=colCrag(mountain,vec2(.32,-.24),vec2(.49,.43),.67,.43);
    float shoulderCrag=colCrag(mountain,vec2(-.48,-.22),vec2(.40,.50),-.53,.50);
    float rearShelf=colCrag(mountain,vec2(-.22,.55),vec2(.48,.32),.34,.40);
    float massif=colSmoothMax(mainCrag,ridge,.055);
    massif=colSmoothMax(massif,shelf,.04);
    massif=colSmoothMax(massif,shoulderCrag,.04);
    massif=colSmoothMax(massif,rearShelf,.035);
    float shoulder=pow(clamp(1.0-radial*radial/1.08,0.0,1.0),.82);
    float ridges=colRidged2(q*2.9,uSeed^0xa317u,uNoiseOctaves);
    float erosion=colFbm2(q*5.7,uSeed^0x137fu,uNoiseOctaves);
    float mountainShape=max(0.0,massif+.12*shoulder+.11*(ridges-.48)*shoulder+.035*erosion*shoulder);
    // Local terraces form stratified escarpments, while talus slopes retain
    // smooth sections. Varying phase avoids concentric regular contour rings.
    float rawHeight=uMountainHeight*mountainShape;
    float terraceStep=max(.235*uMountainHeight/max(uStrataScale,.2),.025*radius);
    float cliffMask=smoothstep(-.10,.12,colFbm2(q*1.8,uSeed^0x6a31u,3));
    float terraced=colTerrace(rawHeight,terraceStep,geology*2.7+.23*p.x-.32*p.y);
    float mountainTop=mix(rawHeight,terraced,.98*cliffMask);
    // Broad broken ledges change both the height and outline of the perimeter;
    // this must read as the exposed foot of a massif, never a uniform disk.
    float baseRelief=clamp(.98+1.25*geology+.70*rimGeology,.50,1.60);
    float top=uLegHeight+uBaseThickness*baseRelief+max(mountainTop,0.0);
    // Broad fractured shelves are part of the underside geometry, rather than
    // extra surface grain. This work runs once per XZ column, not per voxel.
    float underside=uLegHeight+uBaseThickness*(.04+.20*clamp(1.0-radial,0.0,1.0));
    underside+=.016*radius*geology;
    vec2 underDomain=q+warp*.18;
    float underBeds=.22*radius*colFbm2(underDomain*3.4,uSeed^0xe2a9u,4);
    float underShelves=colTerrace(underBeds,.045*radius,geology*.8);
    float underJoints=1.0-smoothstep(.03,.20,colCellGap3(
        vec3(underDomain*4.2,1.71),uSeed^0x73c1u));
    float underRelief=mix(underBeds,underShelves,.85)+radius*(.065*underJoints-.038);
    float rootDistance=4.0*radius;
    for(int leg=0;leg<6;++leg)
        rootDistance=min(rootDistance,length(xz-uLegHip[leg].xz));
    float reliefMask=smoothstep(1.45*uLegThickness,2.2*uLegThickness,rootDistance);
    // Keep the original root welds and rig transition, a substantial roof, and
    // room beneath even when short legs carry a wide, shallow mountain.
    float relievedUnderside=clamp(underside+underRelief,.55*uLegHeight,
        top-max(.065*radius,.35*uBaseThickness));
    underside=mix(underside,relievedUnderside,reliefMask);
    return vec4(top,underside,rim,geology);
}

float colOctagonalDistance(vec2 p)
{
    p=abs(p);
    return max(max(p.x,p.y)*.94,(p.x+p.y)*.69);
}
float colLimb(vec3 p,vec3 a,vec3 b,float ra,float rb,vec3 tangent)
{
    vec3 span=b-a; float length2=max(dot(span,span),1e-8);
    float t=clamp(dot(p-a,span)/length2,0.0,1.0);
    vec3 axis=span*inversesqrt(length2),across=normalize(cross(axis,tangent));
    vec3 delta=p-mix(a,b,t);
    float crossSection=colOctagonalDistance(vec2(dot(delta,tangent),dot(delta,across)));
    float cap=dot(delta,axis);
    float buttress=.12*min(ra,rb)*(1.0-abs(2.0*t-1.0));
    return mix(ra,rb,t)+buttress-length(vec2(crossSection,cap));
}

// x=rocky lower surface, y=inward perimeter chipping. Evaluate only inside a
// foot's small XY/height bounds: no extra volume pass or per-voxel global noise.
vec2 colSoleGeometry(vec2 solePoint,float thickness,float footY,float variation,uint seed)
{
    float radius=max(uBaseRadius,.01);
    vec2 local=solePoint/thickness;
    float voxel=max(uVoxelSize/thickness,1e-5);
    float broad=colFbm3(vec3(local*1.35,4.31+variation*2.7),seed,4,voxel*1.35);
    float fine=clamp(colFbm3(vec3(local*5.3,7.13),seed^0x39e7u,5,voxel*5.3),-.5,.5);
    float slabs=mix(broad,colTerrace(broad,.17,.0),.55);
    float rock=clamp(.5+1.6*slabs,.02,.98);
    float joints=1.0-smoothstep(.02,.17,colCellGap3(
        vec3(local*2.2,3.8+variation),seed^0x429du));

    vec2 hollowPoint=local-vec2(.12,-.08)*(variation-.5);
    hollowPoint*=vec2(1.0+.10*variation,1.08-.10*variation);
    float hollowRadius=colOctagonalDistance(hollowPoint)/.95;
    float bowl=max(1.0-hollowRadius*hollowRadius,0.0);
    float depth=max(0.0,min(.045*radius,min(.55*footY,footY-.020*radius)));
    float rim=.18+.45*rock+.16*fine+.10*joints;
    float centre=.82+.13*rock+.10*fine;
    float roof=depth*mix(rim,centre,bowl*bowl);

    // Three small rock bosses carry the foot. The rest of the rim is raised
    // and fractured, rather than a flat annulus cut by the ground plane.
    float supportDistance=4.0,angle=6.28318530718*variation;
    for(int support=0;support<3;++support)
    {
        vec2 centre=1.08*vec2(cos(angle),sin(angle));
        vec2 delta=(local-centre)*vec2(.94,1.07);
        supportDistance=min(supportDistance,length(delta));
        angle+=2.09439510239;
    }
    supportDistance+=.035*broad;
    roof*=smoothstep(.15,.43,supportDistance);
    float edge=thickness*clamp(.035+.13*rock+.08*joints+.04*(fine+.5),.03,.25);
    return vec2(roof,edge);
}

float colossusDensity(vec3 p,vec4 column)
{
    float radius=max(uBaseRadius,.01),thickness=max(uLegThickness,.01);
    float side=column.z;
    // The bottom bevel removes the sharp cylindrical skirt while retaining
    // a thick overhang above the inset leg roots.
    side-=.08*radius*(1.0-smoothstep(column.y,column.y+uBaseThickness*.65,p.y));
    float mountain=min(side,min((column.x-p.y)*.58,p.y-column.y));
    float result=mountain,soleRoof=0.0;
    for(int leg=0;leg<6;++leg)
    {
        vec3 radial=normalize(vec3(uLegHip[leg].x,0.0,uLegHip[leg].z));
        vec3 tangent=vec3(-radial.z,0.0,radial.x);
        float legVariation=colRandom(uSeed+uint(leg)*0x7f31u);
        float kneeWidth=thickness*mix(1.02,1.17,legVariation);
        float upper=colLimb(p,uLegHip[leg],uLegKnee[leg],thickness*1.25,kneeWidth,tangent);
        float lower=colLimb(p,uLegKnee[leg],uLegAnkle[leg],kneeWidth,thickness*1.10,tangent);
        float limb=colSmoothMax(upper,lower,.025*radius);
        vec3 footDelta=p-uLegSole[leg];
        float footY=max(uLegAnkle[leg].y-uLegSole[leg].y,.01);
        float footRadius=thickness*mix(1.47,1.10,smoothstep(0.0,footY,footDelta.y));
        vec2 solePoint=vec2(dot(footDelta,radial),dot(footDelta,tangent));
        vec2 soleGeometry=vec2(0.0);
        if(footDelta.y>=-2.0*uVoxelSize && footDelta.y<footY &&
           dot(solePoint,solePoint)<3.24*thickness*thickness)
            soleGeometry=colSoleGeometry(solePoint,thickness,footY,legVariation,
                uSeed^(uint(leg)*0x9e3779b9u+0xc571u));
        float edgeFade=1.0-smoothstep(0.0,footY,footDelta.y);
        float foot=footRadius-colOctagonalDistance(solePoint)-soleGeometry.y*edgeFade;
        foot=min(foot,min(footDelta.y,footY+.035*radius-footDelta.y));
        limb=colSmoothMax(limb,foot,.022*radius);
        // Clip after joining foot/ankle and again after surface grain below.
        // Otherwise either union or the final floor clamp fills the relief.
        limb=min(limb,footDelta.y-soleGeometry.x);
        soleRoof=max(soleRoof,soleGeometry.x);
        // The spherical end cap must stay within the underside even for a
        // low mountain and thick limbs. A short overlap keeps the root welded
        // while the massif alone determines its upper geological silhouette.
        float rootCeiling=column.y+min(.06*radius,.45*uBaseThickness);
        limb=min(limb,rootCeiling-p.y);
        // The roots merge vertically into the lower massif, inside its rim.
        result=colSmoothMax(result,limb,.035*radius);
    }
    // The structural body remains solid. Expensive geology is evaluated only
    // around its surface, but all samples still belong to one 512^3 volume.
    if(abs(result)<.095*radius)
    {
        vec3 q=p/radius;
        float voxel=max(uVoxelSize/radius,1e-5);
        float broad=colFbm3(q*4.3,uSeed^0xc153u,min(uNoiseOctaves,5),voxel*4.3);
        float fine=colFbm3(q*19.0,uSeed^0x3f71u,uNoiseOctaves,voxel*19.0);
        float layerPhase=(q.y+.025*q.x-.018*q.z+.035*column.w)*18.0*uStrataScale;
        float seam=pow(.5+.5*cos(layerPhase*6.28318530718),14.0);
        vec3 fractureSpace=q*8.0+vec3(.21*broad,.37*column.w,.14*broad);
        float cracks=1.0-smoothstep(.015,.10,colCellGap3(fractureSpace,uSeed^0x927du));
        float detail=.022*uErosionStrength*broad+.010*uDetailStrength*fine;
        detail-=uFractureStrength*(.009*cracks+.004*seam);
        // The sole owns its relief down to the contact bosses. The final clip
        // preserves that whole lower rock surface after unions and grain.
        float soleFade=smoothstep(.0,.06*radius,p.y);
        result+=detail*radius*soleFade;
    }
    return min(result,p.y-soleRoof);
}
#endif
