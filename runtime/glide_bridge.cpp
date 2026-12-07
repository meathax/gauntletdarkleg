// SPDX-License-Identifier: BSD-3-Clause
// Packet grammar and register metadata adapted from MAME 0.289 voodoo_2.cpp,
// voodoo.h and voodoo_regs.h (copyright Aaron Giles). See THIRD_PARTY_NOTICES.md.
// No Glide implementation source is linked or copied into this component.
#include "glide_bridge.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <sstream>

namespace gdl::glide {
namespace {
uint32_t bits(uint32_t v,unsigned start,unsigned n=1) { return (v>>start)&((uint32_t(1)<<n)-1); }
unsigned popcount(uint32_t v) { unsigned n=0;while(v){v&=v-1;++n;}return n; }
uint32_t as_bits(float v) { uint32_t u;std::memcpy(&u,&v,sizeof u);return u; }
std::string hex(uint32_t v) { std::ostringstream s;s<<"0x"<<std::hex<<v;return s.str(); }
const std::array<RegisterInfo,256> register_map=[] {
    std::array<RegisterInfo,256> r{};
// BEGIN PINNED REGISTER METADATA
    r[0x000/4]={"status","invalid",0xffffffffu,1,false,true};
    r[0x004/4]={"intrCtrl","intrctrl",0xffffffffu,1,true,false};
    r[0x008/4]={"vertexAx","passive",0x0000ffffu,7,true,true};
    r[0x00c/4]={"vertexAy","passive",0x0000ffffu,7,true,true};
    r[0x010/4]={"vertexBx","passive",0x0000ffffu,7,true,true};
    r[0x014/4]={"vertexBy","passive",0x0000ffffu,7,true,true};
    r[0x018/4]={"vertexCx","passive",0x0000ffffu,7,true,true};
    r[0x01c/4]={"vertexCy","passive",0x0000ffffu,7,true,true};
    r[0x020/4]={"startR","passive",0x00ffffffu,1,true,true};
    r[0x024/4]={"startG","passive",0x00ffffffu,1,true,true};
    r[0x028/4]={"startB","passive",0x00ffffffu,1,true,true};
    r[0x02c/4]={"startZ","passive",0xffffffffu,1,true,true};
    r[0x030/4]={"startA","passive",0x00ffffffu,1,true,true};
    r[0x034/4]={"startS","starts",0xffffffffu,6,true,true};
    r[0x038/4]={"startT","startt",0xffffffffu,6,true,true};
    r[0x03c/4]={"startW","startw",0xffffffffu,7,true,true};
    r[0x040/4]={"dRdX","passive",0x00ffffffu,1,true,true};
    r[0x044/4]={"dGdX","passive",0x00ffffffu,1,true,true};
    r[0x048/4]={"dBdX","passive",0x00ffffffu,1,true,true};
    r[0x04c/4]={"dZdX","passive",0xffffffffu,1,true,true};
    r[0x050/4]={"dAdX","passive",0x00ffffffu,1,true,true};
    r[0x054/4]={"dSdX","dsdx",0xffffffffu,6,true,true};
    r[0x058/4]={"dTdX","dtdx",0xffffffffu,6,true,true};
    r[0x05c/4]={"dWdX","dwdx",0xffffffffu,7,true,true};
    r[0x060/4]={"dRdY","passive",0x00ffffffu,1,true,true};
    r[0x064/4]={"dGdY","passive",0x00ffffffu,1,true,true};
    r[0x068/4]={"dBdY","passive",0x00ffffffu,1,true,true};
    r[0x06c/4]={"dZdY","passive",0xffffffffu,1,true,true};
    r[0x070/4]={"dAdY","passive",0x00ffffffu,1,true,true};
    r[0x074/4]={"dSdY","dsdy",0xffffffffu,6,true,true};
    r[0x078/4]={"dTdY","dtdy",0xffffffffu,6,true,true};
    r[0x07c/4]={"dWdY","dwdy",0xffffffffu,7,true,true};
    r[0x080/4]={"triangleCMD","triangle",0xffffffffu,7,true,true};
    r[0x088/4]={"fvertexAx","fpassive_4",0xffffffffu,7,true,true};
    r[0x08c/4]={"fvertexAy","fpassive_4",0xffffffffu,7,true,true};
    r[0x090/4]={"fvertexBx","fpassive_4",0xffffffffu,7,true,true};
    r[0x094/4]={"fvertexBy","fpassive_4",0xffffffffu,7,true,true};
    r[0x098/4]={"fvertexCx","fpassive_4",0xffffffffu,7,true,true};
    r[0x09c/4]={"fvertexCy","fpassive_4",0xffffffffu,7,true,true};
    r[0x0a0/4]={"fstartR","fpassive_12",0xffffffffu,1,true,true};
    r[0x0a4/4]={"fstartG","fpassive_12",0xffffffffu,1,true,true};
    r[0x0a8/4]={"fstartB","fpassive_12",0xffffffffu,1,true,true};
    r[0x0ac/4]={"fstartZ","fpassive_12",0xffffffffu,1,true,true};
    r[0x0b0/4]={"fstartA","fpassive_12",0xffffffffu,1,true,true};
    r[0x0b4/4]={"fstartS","fstarts",0xffffffffu,6,true,true};
    r[0x0b8/4]={"fstartT","fstartt",0xffffffffu,6,true,true};
    r[0x0bc/4]={"fstartW","fstartw",0xffffffffu,7,true,true};
    r[0x0c0/4]={"fdRdX","fpassive_12",0xffffffffu,1,true,true};
    r[0x0c4/4]={"fdGdX","fpassive_12",0xffffffffu,1,true,true};
    r[0x0c8/4]={"fdBdX","fpassive_12",0xffffffffu,1,true,true};
    r[0x0cc/4]={"fdZdX","fpassive_12",0xffffffffu,1,true,true};
    r[0x0d0/4]={"fdAdX","fpassive_12",0xffffffffu,1,true,true};
    r[0x0d4/4]={"fdSdX","fdsdx",0xffffffffu,6,true,true};
    r[0x0d8/4]={"fdTdX","fdtdx",0xffffffffu,6,true,true};
    r[0x0dc/4]={"fdWdX","fdwdx",0xffffffffu,7,true,true};
    r[0x0e0/4]={"fdRdY","fpassive_12",0xffffffffu,1,true,true};
    r[0x0e4/4]={"fdGdY","fpassive_12",0xffffffffu,1,true,true};
    r[0x0e8/4]={"fdBdY","fpassive_12",0xffffffffu,1,true,true};
    r[0x0ec/4]={"fdZdY","fpassive_12",0xffffffffu,1,true,true};
    r[0x0f0/4]={"fdAdY","fpassive_12",0xffffffffu,1,true,true};
    r[0x0f4/4]={"fdSdY","fdsdy",0xffffffffu,6,true,true};
    r[0x0f8/4]={"fdTdY","fdtdy",0xffffffffu,6,true,true};
    r[0x0fc/4]={"fdWdY","fdwdy",0xffffffffu,7,true,true};
    r[0x100/4]={"ftriangleCMD","triangle",0xffffffffu,7,true,true};
    r[0x104/4]={"fbzColorPath","passive",0x3fffffffu,7,true,true};
    r[0x108/4]={"fogMode","passive",0x000000ffu,7,true,true};
    r[0x10c/4]={"alphaMode","passive",0xffffffffu,7,true,true};
    r[0x110/4]={"fbzMode","passive",0x003fffffu,7,true,true};
    r[0x114/4]={"lfbMode","passive",0x0001ffffu,7,true,true};
    r[0x118/4]={"clipLeftRight","passive",0x0fffffffu,7,true,true};
    r[0x11c/4]={"clipLowYHighY","passive",0x0fffffffu,7,true,true};
    r[0x120/4]={"nopCMD","nop",0x00000003u,7,true,true};
    r[0x124/4]={"fastfillCMD","fastfill",0x00000000u,1,true,true};
    r[0x128/4]={"swapbufferCMD","swapbuffer",0x000003ffu,1,true,true};
    r[0x12c/4]={"fogColor","passive",0x00ffffffu,1,true,true};
    r[0x130/4]={"zaColor","passive",0xffffffffu,1,true,true};
    r[0x134/4]={"chromaKey","passive",0x00ffffffu,1,true,true};
    r[0x138/4]={"chromaRange","passive",0x1fffffffu,1,true,true};
    r[0x13c/4]={"userIntrCMD","userintr",0x000003ffu,1,true,true};
    r[0x140/4]={"stipple","passive",0xffffffffu,1,true,true};
    r[0x144/4]={"color0","passive",0xffffffffu,1,true,true};
    r[0x148/4]={"color1","passive",0xffffffffu,1,true,true};
    r[0x14c/4]={"fbiPixelsIn","invalid",0x00ffffffu,1,false,false};
    r[0x150/4]={"fbiChromaFail","invalid",0x00ffffffu,1,false,false};
    r[0x154/4]={"fbiZfuncFail","invalid",0x00ffffffu,1,false,false};
    r[0x158/4]={"fbiAfuncFail","invalid",0x00ffffffu,1,false,false};
    r[0x15c/4]={"fbiPixelsOut","invalid",0x00ffffffu,1,false,false};
    r[0x160/4]={"fogTable[0]","fogtable",0xffffffffu,1,true,true};
    r[0x164/4]={"fogTable[1]","fogtable",0xffffffffu,1,true,true};
    r[0x168/4]={"fogTable[2]","fogtable",0xffffffffu,1,true,true};
    r[0x16c/4]={"fogTable[3]","fogtable",0xffffffffu,1,true,true};
    r[0x170/4]={"fogTable[4]","fogtable",0xffffffffu,1,true,true};
    r[0x174/4]={"fogTable[5]","fogtable",0xffffffffu,1,true,true};
    r[0x178/4]={"fogTable[6]","fogtable",0xffffffffu,1,true,true};
    r[0x17c/4]={"fogTable[7]","fogtable",0xffffffffu,1,true,true};
    r[0x180/4]={"fogTable[8]","fogtable",0xffffffffu,1,true,true};
    r[0x184/4]={"fogTable[9]","fogtable",0xffffffffu,1,true,true};
    r[0x188/4]={"fogTable[10]","fogtable",0xffffffffu,1,true,true};
    r[0x18c/4]={"fogTable[11]","fogtable",0xffffffffu,1,true,true};
    r[0x190/4]={"fogTable[12]","fogtable",0xffffffffu,1,true,true};
    r[0x194/4]={"fogTable[13]","fogtable",0xffffffffu,1,true,true};
    r[0x198/4]={"fogTable[14]","fogtable",0xffffffffu,1,true,true};
    r[0x19c/4]={"fogTable[15]","fogtable",0xffffffffu,1,true,true};
    r[0x1a0/4]={"fogTable[16]","fogtable",0xffffffffu,1,true,true};
    r[0x1a4/4]={"fogTable[17]","fogtable",0xffffffffu,1,true,true};
    r[0x1a8/4]={"fogTable[18]","fogtable",0xffffffffu,1,true,true};
    r[0x1ac/4]={"fogTable[19]","fogtable",0xffffffffu,1,true,true};
    r[0x1b0/4]={"fogTable[20]","fogtable",0xffffffffu,1,true,true};
    r[0x1b4/4]={"fogTable[21]","fogtable",0xffffffffu,1,true,true};
    r[0x1b8/4]={"fogTable[22]","fogtable",0xffffffffu,1,true,true};
    r[0x1bc/4]={"fogTable[23]","fogtable",0xffffffffu,1,true,true};
    r[0x1c0/4]={"fogTable[24]","fogtable",0xffffffffu,1,true,true};
    r[0x1c4/4]={"fogTable[25]","fogtable",0xffffffffu,1,true,true};
    r[0x1c8/4]={"fogTable[26]","fogtable",0xffffffffu,1,true,true};
    r[0x1cc/4]={"fogTable[27]","fogtable",0xffffffffu,1,true,true};
    r[0x1d0/4]={"fogTable[28]","fogtable",0xffffffffu,1,true,true};
    r[0x1d4/4]={"fogTable[29]","fogtable",0xffffffffu,1,true,true};
    r[0x1d8/4]={"fogTable[30]","fogtable",0xffffffffu,1,true,true};
    r[0x1dc/4]={"fogTable[31]","fogtable",0xffffffffu,1,true,true};
    r[0x1e0/4]={"cmdFifoBaseAddr","cmdfifo",0x03ffffffu,1,true,false};
    r[0x1e4/4]={"cmdFifoBump","unimplemented",0x0000ffffu,1,true,false};
    r[0x1e8/4]={"cmdFifoRdPtr","cmdfifoptr",0xffffffffu,1,true,false};
    r[0x1ec/4]={"cmdFifoAMin","cmdfifo",0xffffffffu,1,true,false};
    r[0x1f0/4]={"cmdFifoAMax","cmdfifo",0xffffffffu,1,true,false};
    r[0x1f4/4]={"cmdFifoDepth","cmdfifodepth",0x0000ffffu,1,true,false};
    r[0x1f8/4]={"cmdFifoHoles","cmdfifoholes",0x0000ffffu,1,true,false};
    r[0x200/4]={"fbiInit4","fbiinit",0xffffffffu,1,true,false};
    r[0x204/4]={"vRetrace","invalid",0x00001fffu,1,false,false};
    r[0x208/4]={"backPorch","video2",0x01ffffffu,1,true,false};
    r[0x20c/4]={"videoDimensions","video2",0x07ffffffu,1,true,false};
    r[0x210/4]={"fbiInit0","fbiinit",0x7fffffffu,1,true,false};
    r[0x214/4]={"fbiInit1","fbiinit",0xffffffffu,1,true,false};
    r[0x218/4]={"fbiInit2","fbiinit",0xffffffffu,1,true,false};
    r[0x21c/4]={"fbiInit3","fbiinit",0xffffffffu,1,true,false};
    r[0x220/4]={"hSync","video2",0x07ffffffu,1,true,false};
    r[0x224/4]={"vSync","video2",0x1fffffffu,1,true,false};
    r[0x228/4]={"clutData","clut",0x3fffffffu,1,true,false};
    r[0x22c/4]={"dacData","dac",0x00003fffu,1,true,false};
    r[0x230/4]={"maxRgbDelta","unimplemented",0x00ffffffu,1,true,false};
    r[0x234/4]={"hBorder","unimplemented",0x01ffffffu,1,true,false};
    r[0x238/4]={"vBorder","unimplemented",0x01ffffffu,1,true,false};
    r[0x23c/4]={"borderColor","unimplemented",0x00ffffffu,1,true,false};
    r[0x240/4]={"hvRetrace","invalid",0x07ffffffu,1,false,false};
    r[0x244/4]={"fbiInit5","fbiinit5_7",0xffffffffu,1,true,false};
    r[0x248/4]={"fbiInit6","fbiinit5_7",0x7fffffffu,1,true,false};
    r[0x24c/4]={"fbiInit7","fbiinit5_7",0x0fffffffu,1,true,false};
    r[0x258/4]={"fbiSwapHistory","invalid",0xffffffffu,1,false,false};
    r[0x25c/4]={"fbiTrianglesOut","invalid",0x00ffffffu,1,false,false};
    r[0x260/4]={"sSetupMode","passive",0x000fffffu,1,true,true};
    r[0x264/4]={"sVx","passive",0xffffffffu,1,true,true};
    r[0x268/4]={"sVy","passive",0xffffffffu,1,true,true};
    r[0x26c/4]={"sARGB","sargb",0xffffffffu,1,true,true};
    r[0x270/4]={"sRed","passive",0xffffffffu,1,true,true};
    r[0x274/4]={"sGreen","passive",0xffffffffu,1,true,true};
    r[0x278/4]={"sBlue","passive",0xffffffffu,1,true,true};
    r[0x27c/4]={"sAlpha","passive",0xffffffffu,1,true,true};
    r[0x280/4]={"sVz","passive",0xffffffffu,1,true,true};
    r[0x284/4]={"sWb","passive",0xffffffffu,1,true,true};
    r[0x288/4]={"sWtmu0","passive",0xffffffffu,1,true,true};
    r[0x28c/4]={"sS_W0","passive",0xffffffffu,1,true,true};
    r[0x290/4]={"sT_W0","passive",0xffffffffu,1,true,true};
    r[0x294/4]={"sWtmu1","passive",0xffffffffu,1,true,true};
    r[0x298/4]={"sS_W1","passive",0xffffffffu,1,true,true};
    r[0x29c/4]={"sT_W1","passive",0xffffffffu,1,true,true};
    r[0x2a0/4]={"sDrawTriCMD","draw_tri",0x00000001u,1,true,true};
    r[0x2a4/4]={"sBeginTriCMD","begin_tri",0x00000001u,1,true,true};
    r[0x2c0/4]={"bltSrcBaseAddr","passive",0x003fffffu,1,true,true};
    r[0x2c4/4]={"bltDstBaseAddr","passive",0x003fffffu,1,true,true};
    r[0x2c8/4]={"bltXYStrides","passive",0x0fffffffu,1,true,true};
    r[0x2cc/4]={"bltSrcChromaRange","passive",0xffffffffu,1,true,true};
    r[0x2d0/4]={"bltDstChromaRange","passive",0xffffffffu,1,true,true};
    r[0x2d4/4]={"bltClipX","passive",0x03ffffffu,1,true,true};
    r[0x2d8/4]={"bltClipY","passive",0x03ffffffu,1,true,true};
    r[0x2e0/4]={"bltSrcXY","passive",0x07ffffffu,1,true,true};
    r[0x2e4/4]={"bltDstXY","passive",0xffffffffu,1,true,true};
    r[0x2e8/4]={"bltSize","passive",0xffffffffu,1,true,true};
    r[0x2ec/4]={"bltRop","passive",0x0000ffffu,1,true,true};
    r[0x2f0/4]={"bltColor","passive",0xffffffffu,1,true,true};
    r[0x2f8/4]={"bltCommand","unimplemented",0xffffffffu,1,true,true};
    r[0x2fc/4]={"bltData","passive",0xffffffffu,1,true,true};
    r[0x300/4]={"textureMode","texture",0xffffffffu,6,true,true};
    r[0x304/4]={"tLOD","texture",0xffffffffu,6,true,true};
    r[0x308/4]={"tDetail","texture",0x003fffffu,6,true,true};
    r[0x30c/4]={"texBaseAddr","texture",0x0007ffffu,6,true,true};
    r[0x310/4]={"texBaseAddr_1","texture",0x0007ffffu,6,true,true};
    r[0x314/4]={"texBaseAddr_2","texture",0x0007ffffu,6,true,true};
    r[0x318/4]={"texBaseAddr_3_8","texture",0x0007ffffu,6,true,true};
    r[0x31c/4]={"trexInit0","passive",0xffffffffu,6,true,true};
    r[0x320/4]={"trexInit1","passive",0xffffffffu,6,true,true};
    r[0x324/4]={"nccTable0[0]","palette",0xffffffffu,6,true,true};
    r[0x328/4]={"nccTable0[1]","palette",0xffffffffu,6,true,true};
    r[0x32c/4]={"nccTable0[2]","palette",0xffffffffu,6,true,true};
    r[0x330/4]={"nccTable0[3]","palette",0xffffffffu,6,true,true};
    r[0x334/4]={"nccTable0[4]","palette",0xffffffffu,6,true,true};
    r[0x338/4]={"nccTable0[5]","palette",0xffffffffu,6,true,true};
    r[0x33c/4]={"nccTable0[6]","palette",0xffffffffu,6,true,true};
    r[0x340/4]={"nccTable0[7]","palette",0xffffffffu,6,true,true};
    r[0x344/4]={"nccTable0[8]","palette",0xffffffffu,6,true,true};
    r[0x348/4]={"nccTable0[9]","palette",0xffffffffu,6,true,true};
    r[0x34c/4]={"nccTable0[10]","palette",0xffffffffu,6,true,true};
    r[0x350/4]={"nccTable0[11]","palette",0xffffffffu,6,true,true};
    r[0x354/4]={"nccTable1[0]","palette",0xffffffffu,6,true,true};
    r[0x358/4]={"nccTable1[1]","palette",0xffffffffu,6,true,true};
    r[0x35c/4]={"nccTable1[2]","palette",0xffffffffu,6,true,true};
    r[0x360/4]={"nccTable1[3]","palette",0xffffffffu,6,true,true};
    r[0x364/4]={"nccTable1[4]","palette",0xffffffffu,6,true,true};
    r[0x368/4]={"nccTable1[5]","palette",0xffffffffu,6,true,true};
    r[0x36c/4]={"nccTable1[6]","palette",0xffffffffu,6,true,true};
    r[0x370/4]={"nccTable1[7]","palette",0xffffffffu,6,true,true};
    r[0x374/4]={"nccTable1[8]","palette",0xffffffffu,6,true,true};
    r[0x378/4]={"nccTable1[9]","palette",0xffffffffu,6,true,true};
    r[0x37c/4]={"nccTable1[10]","palette",0xffffffffu,6,true,true};
    r[0x380/4]={"nccTable1[11]","palette",0xffffffffu,6,true,true};
// END PINNED REGISTER METADATA
    {
        static constexpr std::pair<const char*,RegisterHandler> names[]={
            {"invalid",RegisterHandler::invalid},{"unimplemented",RegisterHandler::unimplemented},
            {"passive",RegisterHandler::passive},{"fpassive_4",RegisterHandler::fpassive_4},{"fpassive_12",RegisterHandler::fpassive_12},
            {"starts",RegisterHandler::starts},{"startt",RegisterHandler::startt},{"dsdx",RegisterHandler::dsdx},{"dtdx",RegisterHandler::dtdx},
            {"dsdy",RegisterHandler::dsdy},{"dtdy",RegisterHandler::dtdy},{"fstarts",RegisterHandler::fstarts},{"fstartt",RegisterHandler::fstartt},
            {"fdsdx",RegisterHandler::fdsdx},{"fdtdx",RegisterHandler::fdtdx},{"fdsdy",RegisterHandler::fdsdy},{"fdtdy",RegisterHandler::fdtdy},
            {"startw",RegisterHandler::startw},{"dwdx",RegisterHandler::dwdx},{"dwdy",RegisterHandler::dwdy},{"fstartw",RegisterHandler::fstartw},
            {"fdwdx",RegisterHandler::fdwdx},{"fdwdy",RegisterHandler::fdwdy},{"triangle",RegisterHandler::triangle},{"fastfill",RegisterHandler::fastfill},
            {"begin_tri",RegisterHandler::begin_tri},{"draw_tri",RegisterHandler::draw_tri},{"texture",RegisterHandler::texture},
            {"palette",RegisterHandler::palette},{"fogtable",RegisterHandler::fogtable},{"sargb",RegisterHandler::sargb},{"nop",RegisterHandler::nop},
            {"swapbuffer",RegisterHandler::swapbuffer},{"fbiinit",RegisterHandler::fbiinit},{"fbiinit5_7",RegisterHandler::fbiinit5_7},
            {"intrctrl",RegisterHandler::intrctrl},{"userintr",RegisterHandler::userintr},{"video2",RegisterHandler::video2},{"clut",RegisterHandler::clut},
            {"dac",RegisterHandler::dac},{"cmdfifo",RegisterHandler::cmdfifo},{"cmdfifoptr",RegisterHandler::cmdfifoptr},
            {"cmdfifodepth",RegisterHandler::cmdfifodepth},{"cmdfifoholes",RegisterHandler::cmdfifoholes}};
        for(auto& info:r) {
            info.id=RegisterHandler::other;
            for(const auto& entry:names)if(std::strcmp(info.handler,entry.first)==0){info.id=entry.second;break;}
        }
    }
    return r;
}();
DecodeResult rejected(std::string reason,size_t needed=1) {
    DecodeResult r;r.status=DecodeResult::Status::rejected;r.error=std::move(reason);r.words_needed=needed;return r;
}
// Every rejection of a FIFO register target. The handler id is the table-build
// result of comparing the handler name, so this is the former strcmp test.
bool register_target_ok(uint32_t target,std::string& error) {
    if(target>0xfff){error="register target exceeds the 12-bit FIFO field";return false;}
    unsigned reg=target&255;const auto& info=register_map[reg];
    if(!info.writable){error="write to reserved/read-only Voodoo register "+hex(reg*4);return false;}
    if(info.id==RegisterHandler::unimplemented){error="unimplemented reference register "+std::string(info.name);return false;}
    return true;
}
bool register_write(uint32_t target,uint32_t value,uint8_t available,RegisterWrite& out,std::string& error) {
    if(!register_target_ok(target,error))return false;
    unsigned reg=target&255;const auto& info=register_map[reg];
    uint8_t chips=uint8_t((target>>8)&15);if(!chips)chips=15;
    out.encoded_target=uint16_t(target);out.byte_offset=uint16_t(reg*4);
    out.chips=chips&available&info.chips;out.raw_value=value;out.value=value&info.mask;
    return true;
}
uint32_t mode_for(const StateSnapshot& s) { return s.chips[0][0x260/4].bits; }
}

const RegisterInfo& register_info(uint16_t offset) {
    static const RegisterInfo invalid{};
    return offset<0x400 && !(offset&3)?register_map[offset/4]:invalid;
}
float Vertex::value(Field field) const { float f;uint32_t b=bits[field];std::memcpy(&f,&b,sizeof f);return f; }
Decoder::Decoder(Limits limits):limits_(limits) {}

DecodeResult Decoder::decode(const uint32_t* w,size_t count,uint32_t address) const {
    return decode_impl(w,count,address,nullptr);
}
DecodeStatus Decoder::decode_into(Packet& packet,const uint32_t* w,size_t count,uint32_t address) const {
    auto result=decode_impl(w,count,address,&packet);
    return {result.status,result.words_needed,std::move(result.error)};
}
DecodeStatus Decoder::decode_into_header_only_payload(Packet& packet,const uint32_t* w,size_t count,uint32_t address) const {
    auto result=decode_impl(w,count,address,&packet,Output::header_only_payload);
    return {result.status,result.words_needed,std::move(result.error)};
}
DecodeStatus Decoder::validate_without_payload(const uint32_t* w,size_t count,uint32_t address) const {
    auto result=decode_impl(w,count,address,nullptr,Output::validate_only);
    return {result.status,result.words_needed,std::move(result.error)};
}
DecodeResult Decoder::decode_impl(const uint32_t* w,size_t count,uint32_t address,Packet* output,Output mode) const {
    if(address&3)return rejected("unaligned FIFO packet address");
    if(count==0)return {};
    if(!w)return rejected("null FIFO word buffer");
    uint32_t h=w[0],type=h&7;size_t needed=1;
    if(type>=6)return rejected("unsupported FIFO packet type "+std::to_string(type));
    switch(type) {
    case 0: {
        auto code=bits(h,3,3);needed=code==4?2:1;
        if(h&0xe0000000u)return rejected("reserved bits in control packet",needed);
        if(code!=0&&code!=3)return rejected("unsupported FIFO control operation "+std::to_string(code),needed);
        break;
    }
    case 1: needed=1+(h>>16);break;
    case 2: needed=1+popcount(h>>3);break;
    case 3: {
        if(bits(h,3,3)>2)return rejected("unknown triangle packet command");
        if(h&0x0c3c0000u)return rejected("reserved triangle setup bits");
        unsigned per=2;
        if(h&(1u<<28))per+=bits(h,10,2)?1:0;
        else per+=3*bits(h,10)+bits(h,11);
        per+=bits(h,12)+bits(h,13)+bits(h,14)+2*bits(h,15)+bits(h,16)+2*bits(h,17);
        needed=1+per*bits(h,6,4)+bits(h,29,3);break;
    }
    case 4: needed=1+popcount(bits(h,15,14))+bits(h,29,3);break;
    case 5:
        needed=2+bits(h,3,19);
        if(bits(h,30,2)==1)return rejected("planar YUV packet is unsupported",needed);
        if(bits(h,22,8))return rejected("packet5 byte-disable masks require verified handling",needed);
        break;
    }
    if(needed>limits_.max_packet_words)return rejected("packet exceeds configured word bound",needed);
    if(count<needed){DecodeResult r;r.words_needed=needed;return r;}
    if(uint64_t(address)+needed*4>uint64_t(std::numeric_limits<uint32_t>::max())+1)
        return rejected("FIFO packet address overflow",needed);
    if(mode==Output::validate_only&&type!=3) {
        // The same checks, in the same order, as the operation-building switch
        // below; register payload values are never validated, so only the header
        // (and the packet5 destination word) are read.
        std::string error;
        switch(type) {
        case 1: {
            uint32_t target=bits(h,3,12),inc=bits(h,15),n=h>>16;
            if(n && uint64_t(target)+uint64_t(n-1)*inc>0xfff)return rejected("incrementing register packet crosses target field",needed);
            for(uint32_t i=0;i<n;++i,target+=inc)if(!register_target_ok(target,error))return rejected(error,needed);
            break;
        }
        case 2:
            for(unsigned b=3;b<=31;++b)if(bits(h,b))if(!register_target_ok(0x100+0x2c0/4+b-3,error))return rejected(error,needed);
            break;
        case 4: {
            uint32_t target=bits(h,3,12);
            for(unsigned b=15;b<=28;++b,++target)if(bits(h,b))if(!register_target_ok(target,error))return rejected(error,needed);
            break;
        }
        case 5: {
            const uint32_t destination=w[1];
            if(destination&3)return rejected("unaligned packet5 destination",needed);
            if(destination&0xfe000000u)return rejected("packet5 destination exceeds the verified 25-bit port",needed);
            if(uint64_t(destination)+uint64_t(bits(h,3,19))*4>0x2000000u)return rejected("packet5 write crosses the verified port bound",needed);
            break;
        }
        default:break;
        }
        DecodeResult r;r.status=DecodeResult::Status::complete;r.words_needed=needed;return r;
    }
    std::shared_ptr<Packet> owned;
    Packet* p=output;
    // Caller-owned scratch keeps the heap storage of the previous packet's vertex and
    // memory-word lists, so steady-state decoding allocates nothing.
    std::vector<Vertex> spare_vertices;
    std::vector<uint32_t> spare_words;
    if(p) {
        for(auto& op:p->operations) {
            if(auto* b=std::get_if<VertexBatch>(&op)){if(b->vertices.capacity()>spare_vertices.capacity())spare_vertices=std::move(b->vertices);}
            else if(auto* m=std::get_if<MemoryWrite>(&op)){if(m->words.capacity()>spare_words.capacity())spare_words=std::move(m->words);}
        }
        p->operations.clear();
    } else {owned=std::make_shared<Packet>();p=owned.get();}
    const bool header_only=mode==Output::header_only_payload&&type==5;
    p->address=address;p->header=h;p->raw_words.assign(w,w+(header_only?2:needed));
    size_t at=1;std::string error;
    auto reg=[&](uint32_t target) {
        RegisterWrite v;if(!register_write(target,w[at++],limits_.available_chips,v,error))return false;
        p->operations.emplace_back(v);return true;
    };
    switch(type) {
    case 0: p->operations.emplace_back(Control{bits(h,3,3)==3?Control::Kind::jump_local:Control::Kind::nop,bits(h,6,23)<<2});break;
    case 1: {
        uint32_t target=bits(h,3,12),inc=bits(h,15),n=h>>16;
        if(n && uint64_t(target)+uint64_t(n-1)*inc>0xfff)return rejected("incrementing register packet crosses target field",needed);
        for(uint32_t i=0;i<n;++i,target+=inc)if(!reg(target))return rejected(error,needed);
        break;
    }
    case 2:
        for(unsigned b=3;b<=31;++b)if(bits(h,b))if(!reg(0x100+0x2c0/4+b-3))return rejected(error,needed);
        break;
    case 3: {
        VertexBatch batch;batch.command=uint8_t(bits(h,3,3));batch.setup_mode=bits(h,10,8)|(bits(h,22,4)<<16);
        batch.vertices=std::move(spare_vertices);batch.vertices.clear();
        batch.vertices.reserve(bits(h,6,4));
        for(unsigned n=0;n<bits(h,6,4);++n) {
            Vertex v;v.known=(1u<<Vertex::count)-1;
            auto read=[&](Vertex::Field f){v.bits[f]=w[at++];};
            read(Vertex::x);read(Vertex::y);
            if(bits(h,28)) {
                if(bits(h,10,2)) {
                    auto argb=w[at++];
                    if(bits(h,10)){v.bits[Vertex::r]=as_bits(float(bits(argb,16,8)));v.bits[Vertex::g]=as_bits(float(bits(argb,8,8)));v.bits[Vertex::b]=as_bits(float(bits(argb,0,8)));}
                    if(bits(h,11))v.bits[Vertex::a]=as_bits(float(argb>>24));
                }
            } else {
                if(bits(h,10)){read(Vertex::r);read(Vertex::g);read(Vertex::b);}
                if(bits(h,11))read(Vertex::a);
            }
            if(bits(h,12))read(Vertex::z);
            if(bits(h,13)){read(Vertex::wb);v.bits[Vertex::w0]=v.bits[Vertex::w1]=v.bits[Vertex::wb];}
            if(bits(h,14)){read(Vertex::w0);v.bits[Vertex::w1]=v.bits[Vertex::w0];}
            if(bits(h,15)){read(Vertex::s0);read(Vertex::t0);v.bits[Vertex::s1]=v.bits[Vertex::s0];v.bits[Vertex::t1]=v.bits[Vertex::t0];}
            if(bits(h,16))read(Vertex::w1);
            if(bits(h,17)){read(Vertex::s1);read(Vertex::t1);}
            batch.vertices.push_back(v);
        }
        p->operations.emplace_back(std::move(batch));break;
    }
    case 4: {
        uint32_t target=bits(h,3,12);
        for(unsigned b=15;b<=28;++b,++target)if(bits(h,b))if(!reg(target))return rejected(error,needed);
        break;
    }
    case 5: {
        const uint32_t destination=w[at++];
        if(destination&3)return rejected("unaligned packet5 destination",needed);
        if(destination&0xfe000000u)return rejected("packet5 destination exceeds the verified 25-bit port",needed);
        auto n=bits(h,3,19);
        if(uint64_t(destination)+uint64_t(n)*4>0x2000000u)return rejected("packet5 write crosses the verified port bound",needed);
        MemoryWrite m;m.space=MemorySpace(bits(h,30,2));m.address=destination;
        if(!header_only){m.words=std::move(spare_words);m.words.assign(w+at,w+at+n);}
        p->operations.emplace_back(std::move(m));break;
    }
    }
    DecodeResult r;r.status=DecodeResult::Status::complete;r.words_needed=needed;r.packet=std::move(owned);return r;
}

Capture::Capture(CaptureLimits limits):limits_(limits) {}
std::shared_ptr<const StateSnapshot> Capture::state() const {
    if(!cached_state_)cached_state_=std::make_shared<StateSnapshot>(state_);
    return cached_state_;
}
void Capture::write_shadow(const RegisterWrite& w) {
    bool changed=false;
    for(unsigned c=0;c<3;++c)if(w.chips&(1u<<c)) {
        auto& v=state_.chips[c][w.byte_offset/4];
        changed|=!v.known||v.bits!=w.value;v.bits=w.value;v.known=true;
    }
    // sARGB writes expand into floating-point component setup registers.
    if(w.byte_offset==0x26c) {
        for(auto pair:std::array<std::pair<unsigned,unsigned>,4>{{{0x27c,24},{0x270,16},{0x274,8},{0x278,0}}}) {
            auto& v=state_.chips[0][pair.first/4];uint32_t b=as_bits(float(bits(w.value,pair.second,8)));
            changed|=!v.known||v.bits!=b;v.bits=b;v.known=true;
        }
    }
    if(changed){++state_.revision;cached_state_.reset();}
}
Vertex Capture::register_vertex() const {
    static constexpr std::array<unsigned,Vertex::count> offsets={0x264,0x268,0x270,0x274,0x278,0x27c,0x280,0x284,0x288,0x28c,0x290,0x294,0x298,0x29c};
    Vertex v;
    for(unsigned n=0;n<Vertex::count;++n){const auto& a=state_.chips[0][offsets[n]/4];v.bits[n]=a.bits;if(a.known)v.known|=uint16_t(1u<<n);}
    return v;
}
void Capture::append_vertex(const Vertex& v,bool start,uint32_t mode,size_t op,Record& record) {
    if(start){strip_.fill(v);strip_count_=1;return;}
    if(!(mode&(1u<<16)))strip_[0]=strip_[1];
    strip_[1]=strip_[2];strip_[2]=v;++strip_count_;
    if(strip_count_>=3)record.draws.push_back(DrawSnapshot{strip_,mode,strip_count_,state(),op});
}
bool Capture::record(const DecodeResult& result,uint32_t pc,uint64_t cycles) {
    error_.clear();
    auto fail=[&](const char* s){error_=s;return false;};
    if(result.status!=DecodeResult::Status::complete||!result.packet)return fail("capture requires a complete decoded packet");
    const auto& p=*result.packet;size_t swaps=0;
    for(size_t i=0;i<p.operations.size();++i)if(auto w=std::get_if<RegisterWrite>(&p.operations[i])) {
        if(w->byte_offset==0x128) {
            ++swaps;
            if(i+1!=p.operations.size())return fail("swap within a multi-operation packet needs an explicit event split");
        }
    }
    if(swaps>1)return fail("multiple swaps in one capture packet are unsupported");
    if(records_.size()>=limits_.max_records_per_frame)return fail("frame capture record bound reached");
    if(p.raw_words.size()>limits_.max_words_per_frame-std::min(words_in_frame_,limits_.max_words_per_frame))return fail("frame capture word bound reached");
    if(swaps&&frames_.size()>=limits_.max_completed_frames)return fail("completed frame queue must be drained");
    auto rec=std::make_shared<Record>();rec->sequence=sequence_++;rec->guest_cycles=cycles;rec->guest_pc=pc;rec->packet=result.packet;
    uint32_t swap_command=0;
    for(size_t i=0;i<p.operations.size();++i) {
        const auto& op=p.operations[i];
        if(auto w=std::get_if<RegisterWrite>(&op)) {
            write_shadow(*w);
            // These command handlers in the pinned reference ignore the chip
            // selector even when its intersection with FBI is empty.
            if(w->byte_offset==0x2a4)append_vertex(register_vertex(),true,mode_for(state_),i,*rec);
            if(w->byte_offset==0x2a0)append_vertex(register_vertex(),false,mode_for(state_),i,*rec);
            if(w->byte_offset==0x128)swap_command=w->value;
        } else if(auto b=std::get_if<VertexBatch>(&op)) {
            RegisterWrite setup;std::string ignored;register_write(0x100+0x260/4,b->setup_mode,7,setup,ignored);write_shadow(setup);
            for(size_t j=0;j<b->vertices.size();++j)append_vertex(b->vertices[j],(b->command==1&&j==0)||(b->command==0&&j%3==0),b->setup_mode,i,*rec);
        } else if(auto m=std::get_if<MemoryWrite>(&op)) {
            if(m->space==MemorySpace::texture_port&&!m->words.empty()){++state_.texture_epoch;++state_.revision;cached_state_.reset();}
        }
    }
    rec->state_after=state();records_.push_back(rec);words_in_frame_+=p.raw_words.size();
    if(swaps) {
        auto frame=std::make_shared<FrameSnapshot>();frame->index=frame_index_++;frame->guest_cycles=cycles;frame->swap_command=swap_command;
        frame->records=std::move(records_);frame->state=state();frames_.push_back(frame);records_.clear();words_in_frame_=0;
    }
    return true;
}
std::shared_ptr<const FrameSnapshot> Capture::take_frame() {
    if(frames_.empty())return {};
    auto p=frames_.front();frames_.pop_front();return p;
}
} // namespace gdl::glide
