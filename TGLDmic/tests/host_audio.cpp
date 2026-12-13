#include "../hal/EnhancedAudio.hpp"
#include <cassert>
#include <cstdint>
using namespace EnhancedAudio;
int main() {
    assert(EnhancedAudio::readableWindow(100,128,300,8192,256));
    assert(!EnhancedAudio::readableWindow(299,128,300,8192,256));
    assert(!EnhancedAudio::readableWindow(1,128,9000,8192,256));
    assert(!EnhancedAudio::readableWindow(UINT64_MAX,1,100,8192,256));
    assert(validGeometry(1,65536,4));
    assert(validGeometry(2,65536,8));
    assert(validGeometry(4,65536,16));
    assert(!validGeometry(3,65536,12));
    assert(!validGeometry(2,65536,16));
    float o[2];
    int32_t mono[] = {1073741824};
    stereo(mono,1,1,1,o); assert(o[0]==.5f && o[1]==.5f);
    int32_t dual[] = {1073741824,-1073741824};
    stereo(dual,2,2,1,o); assert(o[0]==.5f && o[1]==-.5f);
    int32_t quad[] = {0,0,1073741824,-1073741824};
    stereo(quad,4,1,1,o); assert(o[0]==.5f && o[1]==-.5f);
    stereo(quad,4,2,1,o); assert(o[0]==.25f && o[1]==-.25f);
    stereo(dual,2,0,4,o); assert(o[0]==1.f && o[1]==-1.f);
}
