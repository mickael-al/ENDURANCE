#version 450 core
// Each ray is clipped against this chunk in CPU double precision first. The
// shader only sees short chunk-local coordinates, including in distant worlds.
layout(local_size_x = 128) in;
layout(std430,binding=0) readonly buffer TerrainVertices { uint vertices[]; };
struct RayJob { uvec4 geometry; vec4 origin; vec4 direction; vec4 metric; };
layout(std430,binding=1) readonly buffer RayJobs { RayJob jobs[]; };
layout(std430,binding=2) writeonly buffer RayHits { vec4 hits[]; };
shared vec4 best[128];
vec3 position(uint vertex,float scale)
{
    uint a=vertices[vertex*3u],b=vertices[vertex*3u+1u];
    return vec3(a&65535u,a>>16u,b&65535u)*scale;
}
void main()
{
    uint lane=gl_LocalInvocationID.x,jobID=gl_WorkGroupID.x;
    RayJob job=jobs[jobID];
    vec4 hit=vec4(3.402823e38,0,0,0);
    for(uint t=lane;t<job.geometry.y;t+=128u)
    {
        uint first=job.geometry.x+t*3u;
        vec3 a=position(first,job.metric.x),b=position(first+1u,job.metric.x),c=position(first+2u,job.metric.x);
        vec3 e1=b-a,e2=c-a,p=cross(job.direction.xyz,e2);
        float determinant=dot(e1,p);
        if(abs(determinant)<1e-10)continue;
        vec3 offset=job.origin.xyz-a;
        float inverse=1.0/determinant,u=dot(offset,p)*inverse;
        if(u < -1e-5 || u > 1.00001)continue;
        vec3 q=cross(offset,e1);
        float v=dot(job.direction.xyz,q)*inverse;
        if(v < -1e-5 || u+v > 1.00001)continue;
        float distance=dot(e2,q)*inverse;
        if(distance < -job.metric.y || distance > job.direction.w+job.metric.y || distance>=hit.x)continue;
        vec3 normal=cross(e1,e2);
        float squareLength=dot(normal,normal);
        if(squareLength<1e-16)continue;
        normal*=inversesqrt(squareLength);
        if(dot(normal,job.direction.xyz)>0)normal=-normal;
        hit=vec4(max(distance,0.0),normal);
    }
    best[lane]=hit;barrier();
    for(uint stride=64u;stride>0;stride>>=1u)
    {
        if(lane<stride && best[lane+stride].x<best[lane].x)best[lane]=best[lane+stride];
        barrier();
    }
    if(lane==0u)hits[jobID]=best[0];
}
