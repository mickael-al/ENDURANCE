#version 450 core
// One workgroup per (published mesh, XZ query); existing 12-byte packed terrain
// vertices are read in place. Everything is relative to that chunk, preserving
// precision without FP64 shader arithmetic or copying geometry to the CPU.
layout(local_size_x = 128) in;
layout(std430, binding = 0) readonly buffer TerrainVertices { uint vertices[]; };
struct QueryJob
{
    uvec4 geometry; // first vertex, triangle count, unused, unused
    vec4 point;    // local X, local Z, minimum local Y, maximum local Y
    vec4 metric;   // extent / 65534, unused
};
layout(std430, binding = 1) readonly buffer QueryJobs { QueryJob jobs[]; };
layout(std430, binding = 2) writeonly buffer QueryHits { vec4 hits[]; };
shared vec4 best[128]; // local height, normal XYZ; invalid has normal = 0

vec3 position(uint vertex, float scale)
{
    uint a = vertices[vertex * 3u], b = vertices[vertex * 3u + 1u];
    return vec3(a & 65535u, a >> 16u, b & 65535u) * scale;
}

void main()
{
    uint lane = gl_LocalInvocationID.x, jobID = gl_WorkGroupID.x;
    QueryJob job = jobs[jobID];
    vec4 hit = vec4(-3.402823e38, 0.0, 0.0, 0.0);
    for (uint t = lane; t < job.geometry.y; t += 128u)
    {
        uint first = job.geometry.x + 3u * t;
        vec3 a = position(first, job.metric.x);
        vec3 b = position(first + 1u, job.metric.x);
        vec3 c = position(first + 2u, job.metric.x);
        vec2 ab = b.xz - a.xz, ac = c.xz - a.xz, p = job.point.xy - a.xz;
        float determinant = ab.x * ac.y - ab.y * ac.x;
        // Vertical or quantization-collapsed triangles provide no support.
        if (abs(determinant) < 1e-10) continue;
        float u = (p.x * ac.y - p.y * ac.x) / determinant;
        float v = (ab.x * p.y - ab.y * p.x) / determinant;
        if (u < -1e-5 || v < -1e-5 || u + v > 1.00001) continue;
        float y = a.y + u * (b.y - a.y) + v * (c.y - a.y);
        if (y < job.point.z || y > job.point.w || y <= hit.x) continue;
        vec3 n = normalize(cross(b - a, c - a));
        // The query is a top surface query even if a mesh happens to reverse
        // winding; using the geometric normal is consistent with foot contact.
        if (n.y < 0.0) n = -n;
        hit = vec4(y, n);
    }
    best[lane] = hit;
    barrier();
    for (uint stride = 64u; stride > 0u; stride >>= 1u)
    {
        if (lane < stride && best[lane + stride].x > best[lane].x)
            best[lane] = best[lane + stride];
        barrier();
    }
    if (lane == 0u) hits[jobID] = best[0];
}
