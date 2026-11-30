#version 450 core
layout(local_size_x=256, local_size_y=1, local_size_z=1) in;
// ParticleSystem batches this compatibility dispatch after the draw. Footstep
// positions are evaluated analytically from CPU age in the vertex shader;
// neither its clamped simulation dt nor uninitialized particle records are used.
void main() {}
