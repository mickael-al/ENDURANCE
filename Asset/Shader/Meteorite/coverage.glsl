#ifndef ENDURANCE_METEOR_COVERAGE
#define ENDURANCE_METEOR_COVERAGE
// Ordered coverage only during the event's short departure fade; fully visible
// rock does not discard pixels. Same rule in geometry and shadow passes.
void meteorCoverage(float visibility)
{
    if(visibility>=1.0)return;
    const int dither[16]=int[16](0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5);
    ivec2 pixel=ivec2(gl_FragCoord.xy)&3;
    if(visibility<=(float(dither[pixel.x+4*pixel.y])+0.5)/16.0)discard;
}
#endif
