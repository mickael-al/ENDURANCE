#ifndef ENDURANCE_METEOR_INSTANCES
#define ENDURANCE_METEOR_INSTANCES
struct MeteorInstance { mat4 model; vec4 presentation; }; // visibility, heat, reserved
layout(std430,binding=4) readonly buffer MeteorInstances { MeteorInstance meteors[]; } meteor;
#endif
