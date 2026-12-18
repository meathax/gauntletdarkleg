// SPDX-License-Identifier: BSD-3-Clause
// gdl_gpu_replay: offline Direct3D 12 replay of a GDL_VOODOO_DUMP capture.
// Phase 2 prototype; see docs/gpu_renderer.md.
#include "d3d12_backend.h"
#include "dump_format.h"
#include "voodoo_state.h"
#include "../glide_bridge.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace gdl::gpu;

namespace {
void usage() {
    std::puts(
        "gdl_gpu_replay --dump FILE [options]\n"
        "  --census FILE.json     write the render-state census (no GPU needed with --no-render)\n"
        "  --no-render            parse and track state only\n"
        "  --out DIR              directory for rendered frames (must exist)\n"
        "  --frames LIST          comma-separated scanout sequence numbers to save\n"
        "  --every N              also save every Nth scanout (0-based multiples of N)\n"
        "  --scale N              internal resolution multiple (default 1)\n"
        "  --raw                  also save the un-quantised RGBA8 target (no 565/dither/CLUT)\n"
        "  --stop-after N         stop after scanout sequence N\n"
        "  --exact                verification mode: bit-exact dithered RGB565 framebuffer and blending\n"
        "                         (copies the destination under every blended triangle; slow by design)\n"
        "  --warp                 use the WARP software adapter\n"
        "  --setup-fixture FILE   instead of a dump: replay a prepared MAME setup fixture (the text\n"
        "                         tools/gpu/replay_setup_fixture_gpu.py writes) in exact mode and\n"
        "                         compare every colour read-back with the reference image\n"
        "PPM names: frame_<seq>_<scale>x.ppm (display path) and frame_<seq>_<scale>x_raw.ppm");
}
void write_ppm(const std::string& path,uint32_t width,uint32_t height,const std::vector<uint8_t>& rgb) {
    std::ofstream out(path,std::ios::binary);
    if(!out)throw std::runtime_error("cannot write "+path);
    out<<"P6\n"<<width<<" "<<height<<"\n255\n";
    out.write(reinterpret_cast<const char*>(rgb.data()),std::streamsize(rgb.size()));
}
// Hardware-verified Voodoo dither equations (MAME dither_helper).
const uint8_t dither4[16]={0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
const uint8_t dither2[16]={8,10,8,10,11,9,11,9,8,10,8,10,11,9,11,9};

// Replays the register writes of a pinned-MAME setup fixture (tests/fixtures/voodoo_setup_*) through
// VoodooState and the Direct3D 12 backend in exact mode, and compares the RGB565 colour buffer with
// each recorded linear-framebuffer read-back. Depth read-backs are not compared (the GPU depth
// buffer is not the 16-bit auxiliary buffer). Prints one JSON object; returns 0 when all are equal.
int setup_fixture(const std::string& path,bool warp) {
    std::ifstream in(path);
    if(!in)throw std::runtime_error("cannot open "+path);
    auto gpu=create_d3d12_backend(1,warp,true);
    VoodooState state(gpu.get());
    std::string line,current;
    uint64_t writes=0,images=0,pixels=0,mismatches=0,cases=0;
    std::ostringstream detail;
    while(std::getline(in,line)) {
        std::istringstream row(line);
        std::string word;row>>word;
        if(word=="SEED_LAYOUT") {
            uint32_t l[9];for(auto& v:l)row>>v;   // rowpixels, rgb0..2, aux, front, back, lfb stride log2, yorigin
            const uint32_t layout[13]={l[0],l[1],l[2],l[3],l[4],l[5],l[6],l[7],l[8],512,384,0,0};
            state.set_layout(layout,13);
            gpu->set_dimensions(std::max<uint32_t>(l[0],512),std::max<uint32_t>(384,l[8]+1));
        } else if(word=="CASE") {
            row>>current;++cases;
        } else if(word=="WRITE") {
            uint32_t offset=0,value=0;row>>offset>>value;
            const auto& info=gdl::glide::register_info(uint16_t(offset));
            state.write_register(7u&info.chips,offset/4,value&info.mask);   // as the device records a PIO write
            ++writes;
        } else if(word=="PIXELS") {
            std::string name;uint32_t width=0,height=0,stride=0;row>>name>>width>>height>>stride;
            if(name.size()<6||name.compare(name.size()-6,6,"_color")!=0)continue;
            std::string file;std::getline(row,file);
            const size_t a=file.find(char(34)),b=file.rfind(char(34));
            if(a==std::string::npos||b<=a)throw std::runtime_error("bad PIXELS line");
            file=file.substr(a+1,b-a-1);
            std::string decoded;                       // JSON string: only backslash escapes occur in paths
            for(size_t i=0;i<file.size();++i){if(file[i]==char(92)&&i+1<file.size())++i;decoded+=file[i];}
            std::ifstream image(decoded,std::ios::binary);
            std::vector<uint16_t> expected(size_t(width)*height);
            if(!image.read(reinterpret_cast<char*>(expected.data()),std::streamsize(expected.size()*2)))throw std::runtime_error("cannot read "+decoded);
            state.flush_lfb();
            const std::vector<uint32_t> actual=gpu->read_color(state.back_buffer());
            const uint32_t pitch=gpu->target_width();
            if(width>pitch||size_t(height)*pitch>actual.size())throw std::runtime_error("PIXELS "+name+": larger than the render target (no SEED_LAYOUT before it?)");
            uint64_t different=0;
            for(uint32_t y=0;y<height;++y)for(uint32_t x=0;x<width;++x) {
                const uint32_t p=actual[size_t(y)*pitch+x];
                const uint16_t rgb565=uint16_t((((p&255)>>3)<<11)|((((p>>8)&255)>>2)<<5)|(((p>>16)&255)>>3));
                if(rgb565!=expected[size_t(y)*width+x]) {
                    if(!different++)detail<<(mismatches?",":"")<<"{"<<char(34)<<"image"<<char(34)<<":"<<char(34)<<name<<char(34)<<","<<char(34)<<"first"<<char(34)<<":["<<x<<","<<y<<","<<rgb565<<","<<expected[size_t(y)*width+x]<<"]}";
                }
            }
            ++images;pixels+=uint64_t(width)*height;mismatches+=different;
        }
    }
    gpu->finish();
    std::printf("{%cvalid%c:%s,%ccases%c:%llu,%cregister_writes%c:%llu,%ccolour_images%c:%llu,%cpixel_comparisons%c:%llu,%cmismatches%c:%llu,%csetup_triangles%c:%llu,%ctriangles_drawn%c:%llu,%cfirst_mismatches%c:[%s]}%c",
        34,34,mismatches?"false":"true",34,34,(unsigned long long)cases,34,34,(unsigned long long)writes,34,34,(unsigned long long)images,
        34,34,(unsigned long long)pixels,34,34,(unsigned long long)mismatches,34,34,(unsigned long long)state.census.setup_triangles,
        34,34,(unsigned long long)state.census.triangles,34,34,detail.str().c_str(),10);
    return mismatches?1:0;
}
}

int main(int argc,char** argv) {
    try {
        std::string dump_path,census_path,out_dir,fixture_path;
        std::set<uint64_t> wanted;
        uint64_t every=0,stop_after=~0ull;
        unsigned scale=1;
        bool render=true,raw=false,warp=false,exact=false;
        for(int i=1;i<argc;++i) {
            const std::string arg=argv[i];
            auto value=[&]{if(i+1>=argc)throw std::runtime_error("missing value for "+arg);return std::string(argv[++i]);};
            if(arg=="--dump")dump_path=value();
            else if(arg=="--census")census_path=value();
            else if(arg=="--no-render")render=false;
            else if(arg=="--out")out_dir=value();
            else if(arg=="--frames") {
                const std::string list=value();size_t at=0;
                while(at<list.size()){size_t used=0;wanted.insert(std::stoull(list.substr(at),&used));at+=used;if(at<list.size()&&list[at]==',')++at;}
            }
            else if(arg=="--every")every=std::stoull(value());
            else if(arg=="--scale")scale=unsigned(std::stoul(value()));
            else if(arg=="--raw")raw=true;
            else if(arg=="--warp")warp=true;
            else if(arg=="--setup-fixture")fixture_path=value();
            else if(arg=="--exact")exact=true;
            else if(arg=="--stop-after")stop_after=std::stoull(value());
            else if(arg=="--help"||arg=="-h"){usage();return 0;}
            else throw std::runtime_error("unknown option "+arg);
        }
        if(!fixture_path.empty())return setup_fixture(fixture_path,warp);
        if(dump_path.empty()){usage();return 1;}
        if(scale<1||scale>16)throw std::runtime_error("--scale must be 1..16");
        if(render&&out_dir.empty())throw std::runtime_error("--out is required unless --no-render is given");

        std::unique_ptr<GpuBackend> gpu;
        if(render)gpu=create_d3d12_backend(scale,warp,exact);
        VoodooState state(gpu.get());
        DumpReader reader(dump_path);
        DumpTag tag;
        std::vector<uint32_t> w;
        uint32_t width=0,height=0;          // programmed video dimensions
        std::array<uint8_t,128> clut{};     // red[32], green[64], blue[32]
        bool clut_valid=false;
        uint64_t next_sequence=0,saved=0,records=0;
        std::vector<uint8_t> display,rawimage; // current scanout being assembled (RGB)
        uint32_t frame_w=0,frame_h=0;
        const auto is_wanted=[&](uint64_t seq){return wanted.count(seq)||(every&&seq%every==0);};
        const auto start_time=std::chrono::steady_clock::now();

        while(reader.next(tag,w)) {
            ++records;
            switch(tag) {
            case DumpTag::reset:state.reset();if(gpu)gpu->reset();break;
            case DumpTag::init_enable:if(!w.empty())state.set_init_enable(w[0]);break;
            case DumpTag::reg:
                for(size_t i=0;i+1<w.size();i+=2)state.write_register(w[i]>>8,w[i]&255,w[i+1]);
                break;
            case DumpTag::vertex:state.vertex_packet(w.data(),w.size());break;
            case DumpTag::texture:
                for(size_t i=1;i<w.size();++i)state.write_texture(w[0]+uint32_t(i-1)*4,w[i]);
                break;
            case DumpTag::lfb:
                for(size_t i=0;i+2<w.size();i+=3)state.write_lfb(w[i],w[i+1],w[i+2]);
                break;
            case DumpTag::fbraw:state.census.fbraw_words+=w.empty()?0:w.size()-1;break;
            case DumpTag::lfb_read:state.census.lfb_reads+=w.size()/2;break;
            case DumpTag::swap:if(!w.empty())state.swap(w[0]);break;
            case DumpTag::layout:
                state.set_layout(w.data(),w.size());
                width=w[9];height=w[10];
                // Row pitch can exceed the visible width; yorigin+1 rows must exist for flipped draws.
                if(gpu&&w[0])gpu->set_dimensions(std::max(w[0],width),std::max(height,w[8]+1));
                break;
            case DumpTag::clut:
                if(w.size()>=32){std::memcpy(clut.data(),w.data(),128);clut_valid=true;}
                break;
            case DumpTag::partial: {
                // Rows first..last of the visible area are latched from the front buffer now.
                if(!gpu||!is_wanted(next_sequence)||w.size()<3||!width||!height||!gpu->target_width())break;
                state.flush_lfb();
                const uint32_t first=w[0],last=w[1];
                const bool blank=w[2]!=0;
                // The scanout shows the programmed width minus what the beam cannot reach;
                // the frame record carries the exact size, so assemble at full width here.
                if(frame_w!=gpu->target_width()*scale||frame_h!=gpu->target_height()*scale) {
                    frame_w=gpu->target_width()*scale;frame_h=gpu->target_height()*scale;
                    display.assign(size_t(frame_w)*frame_h*3,0);rawimage.assign(size_t(frame_w)*frame_h*3,0);
                }
                const std::vector<uint32_t> pixels=gpu->read_color(state.front_buffer()); // RGBA8 + tag in alpha
                for(uint32_t row=first*scale;row<(last+1)*scale&&row<frame_h;++row) {
                    for(uint32_t x=0;x<frame_w;++x) {
                        const size_t at=size_t(row)*frame_w+x;
                        const uint32_t p=blank?0:pixels[at];
                        uint32_t r=p&0xff,g=(p>>8)&0xff,b=(p>>16)&0xff;
                        rawimage[at*3]=uint8_t(r);rawimage[at*3+1]=uint8_t(g);rawimage[at*3+2]=uint8_t(b);
                        // 565 store exactly like the device, then the DAC/CLUT tables.
                        uint32_t r5,g6,b5;
                        const uint32_t d=p>>24;
                        if(d&1) {
                            const uint8_t* m=(d&2)?dither2:dither4;
                            const uint32_t drow=(d&4)?state.yorigin()-row/scale:row/scale;
                            const uint32_t dv=m[(drow&3)*4+((x/scale)&3)];
                            r5=((r<<1)-(r>>4)+(r>>7)+dv)>>4;g6=((g<<2)-(g>>4)+(g>>6)+dv)>>4;b5=((b<<1)-(b>>4)+(b>>7)+dv)>>4;
                        } else {r5=r>>3;g6=g>>2;b5=b>>3;}
                        if(blank){display[at*3]=display[at*3+1]=display[at*3+2]=0;continue;}
                        if(clut_valid){display[at*3]=clut[r5&31];display[at*3+1]=clut[32+(g6&63)];display[at*3+2]=clut[96+(b5&31)];}
                        else{display[at*3]=uint8_t((r5<<3)|(r5>>2));display[at*3+1]=uint8_t((g6<<2)|(g6>>4));display[at*3+2]=uint8_t((b5<<3)|(b5>>2));}
                    }
                }
                break;
            }
            case DumpTag::frame: {
                if(w.size()<6)break;
                const uint64_t sequence=uint64_t(w[0])|(uint64_t(w[1])<<32);
                ++state.census.frames;
                if(gpu&&is_wanted(sequence)&&frame_w) {
                    // Crop to the scanout size the device reported (1x: w[4] x w[5]).
                    const uint32_t cw=std::min(frame_w,w[4]*scale),ch=std::min(frame_h,w[5]*scale);
                    auto crop=[&](const std::vector<uint8_t>& src) {
                        std::vector<uint8_t> out(size_t(cw)*ch*3);
                        for(uint32_t y=0;y<ch;++y)std::memcpy(out.data()+size_t(y)*cw*3,src.data()+size_t(y)*frame_w*3,size_t(cw)*3);
                        return out;
                    };
                    char name[128];
                    std::snprintf(name,sizeof name,"/frame_%06llu_%ux.ppm",(unsigned long long)sequence,scale);
                    write_ppm(out_dir+name,cw,ch,crop(display));
                    if(raw) {
                        std::snprintf(name,sizeof name,"/frame_%06llu_%ux_raw.ppm",(unsigned long long)sequence,scale);
                        write_ppm(out_dir+name,cw,ch,crop(rawimage));
                    }
                    ++saved;
                }
                next_sequence=sequence+1;
                if(sequence>=stop_after)goto done;
                break;
            }
            default:break;
            }
        }
    done:
        state.flush_lfb();
        if(gpu)gpu->finish();
        const double seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-start_time).count();
        std::printf("records=%llu bytes=%llu truncated=%d frames=%llu swaps=%llu triangles=%llu culled=%llu fastfills=%llu saved=%llu seconds=%.2f\n",
            (unsigned long long)records,(unsigned long long)reader.bytes(),int(reader.truncated()),
            (unsigned long long)state.census.frames,(unsigned long long)state.census.swaps,
            (unsigned long long)state.census.triangles,(unsigned long long)state.census.culled,
            (unsigned long long)state.census.fastfills,(unsigned long long)saved,seconds);
        if(gpu)std::printf("%s\n",gpu->statistics().c_str());
        if(!census_path.empty()) {
            std::ofstream out(census_path,std::ios::binary);
            out<<state.census.json();
        }
        return 0;
    } catch(const std::exception& e) {
        std::fprintf(stderr,"gdl_gpu_replay: %s\n",e.what());
        return 1;
    }
}
