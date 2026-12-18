#include "move_file_retry.h"
#include "gdl_runtime.h"
#include <filesystem>
#include <fstream>
#include <random>
#include <cerrno>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace {
namespace fs=std::filesystem;
constexpr size_t nvram_size=32768;
std::vector<uint8_t> read_state_file(const fs::path &path,size_t expected) {
    if(!fs::is_regular_file(path))throw std::runtime_error("state input must be a regular file");
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    if(!in||in.tellg()!=(std::streamoff)expected)throw std::runtime_error("state image must be exactly "+std::to_string(expected)+" bytes");
    std::vector<uint8_t> bytes(expected);in.seekg(0);in.read((char*)bytes.data(),bytes.size());
    if(!in)throw std::runtime_error("cannot read state image");
    return bytes;
}
bool same_path(const fs::path &a,const fs::path &b) {
    if(a.empty()||b.empty())return false;
    if(fs::exists(a)&&fs::exists(b))return fs::equivalent(a,b);
    return fs::weakly_canonical(a)==fs::weakly_canonical(b);
}
void atomic_nvram_write(const fs::path &target,const std::vector<uint8_t> &bytes,bool replace) {
    auto parent=target.parent_path();if(parent.empty())parent=".";
    fs::create_directories(parent);
    std::random_device random;fs::path temporary;
#ifdef _WIN32
    HANDLE output=INVALID_HANDLE_VALUE;
#else
    int output=-1;
#endif
    for(unsigned attempt=0;attempt<8;attempt++) {
        temporary=parent/(".gdl-nvram-"+std::to_string((uint64_t(random())<<32)|random())+".tmp");
#ifdef _WIN32
        output=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(output!=INVALID_HANDLE_VALUE)break;
        if(GetLastError()!=ERROR_FILE_EXISTS&&GetLastError()!=ERROR_ALREADY_EXISTS)throw std::runtime_error("cannot create temporary NVRAM file");
#else
        output=::open(temporary.c_str(),O_WRONLY|O_CREAT|O_EXCL,0600);
        if(output>=0)break;
        if(errno!=EEXIST)throw std::runtime_error("cannot create temporary NVRAM file");
#endif
    }
#ifdef _WIN32
    if(output==INVALID_HANDLE_VALUE)throw std::runtime_error("cannot allocate unique NVRAM temporary file");
#else
    if(output<0)throw std::runtime_error("cannot allocate unique NVRAM temporary file");
#endif
    try {
#ifdef _WIN32
        DWORD written=0;
        if(!WriteFile(output,bytes.data(),(DWORD)bytes.size(),&written,nullptr)||written!=bytes.size()||!FlushFileBuffers(output))
            throw std::runtime_error("temporary NVRAM write failed");
        if(!CloseHandle(output)){output=INVALID_HANDLE_VALUE;throw std::runtime_error("temporary NVRAM close failed");}
        output=INVALID_HANDLE_VALUE;
        if(!gdl::move_file_retrying(temporary.c_str(),target.c_str(),MOVEFILE_WRITE_THROUGH|(replace?MOVEFILE_REPLACE_EXISTING:0)))
            throw std::runtime_error("atomic NVRAM replacement failed");
#else
        size_t offset=0;
        while(offset<bytes.size()) {
            auto n=::write(output,bytes.data()+offset,bytes.size()-offset);
            if(n<0&&errno==EINTR)continue;
            if(n<=0)throw std::runtime_error("temporary NVRAM write failed");
            offset+=(size_t)n;
        }
        if(::fsync(output)!=0)throw std::runtime_error("temporary NVRAM flush failed");
        if(::close(output)!=0){output=-1;throw std::runtime_error("temporary NVRAM close failed");}
        output=-1;
        if(replace)fs::rename(temporary,target);
        else {
            // A fresh destination must never overwrite a file created concurrently.
            if(::link(temporary.c_str(),target.c_str())!=0) {
                if(errno==EEXIST)throw std::runtime_error("atomic NVRAM creation failed");
                // FAT and exFAT have no hard links. Create the destination exclusively
                // instead, so an existing file still cannot be overwritten.
                output=::open(target.c_str(),O_WRONLY|O_CREAT|O_EXCL,0600);
                if(output<0)throw std::runtime_error("atomic NVRAM creation failed");
                bool complete=true;
                for(size_t done=0;complete&&done<bytes.size();) {
                    auto n=::write(output,bytes.data()+done,bytes.size()-done);
                    if(n<0&&errno==EINTR)continue;
                    if(n<=0)complete=false;
                    else done+=(size_t)n;
                }
                if(complete&&::fsync(output)!=0)complete=false;
                if(::close(output)!=0)complete=false;
                output=-1;
                if(!complete) {
                    // This call created the file, so removing the partial copy loses nothing.
                    std::error_code failed;fs::remove(target,failed);
                    throw std::runtime_error("NVRAM creation failed");
                }
            }
            std::error_code ec;fs::remove(temporary,ec);
        }
#endif
    }catch(...) {
#ifdef _WIN32
        if(output!=INVALID_HANDLE_VALUE)CloseHandle(output);
#else
        if(output>=0)::close(output);
#endif
        std::error_code ec;fs::remove(temporary,ec);throw;
    }
}

void save_persistent_image(gdl::Machine &machine,const std::string &path,const char *role,
    std::string &known_path,std::vector<uint8_t> &known_bytes,std::vector<uint8_t> bytes) {
    if(path.empty())throw std::runtime_error("empty NVRAM export path");
    machine.output_paths.add_output(path,role);machine.output_paths.validate_output(path,role);
    fs::path target(path);
    if(same_path(target,machine.disk_path))throw std::runtime_error("NVRAM export cannot overwrite the original disk image");
    std::error_code ec;
    if(fs::is_symlink(fs::symlink_status(target,ec)))throw std::runtime_error("NVRAM export target cannot be a symbolic link");
    bool existing=fs::exists(target);
    if(existing) {
        if(!same_path(target,known_path))throw std::runtime_error("refusing to overwrite an unrelated existing file with NVRAM");
        if(read_state_file(target,bytes.size())!=known_bytes)throw std::runtime_error("NVRAM export target changed since it was loaded or saved");
    }
    atomic_nvram_write(target,bytes,existing);
    known_path=path;known_bytes=std::move(bytes);
}
}

namespace gdl {
void Machine::attach_dcs_rom(const std::string &path) {
    if(executing||!hardware_attached)throw std::runtime_error("attach DCS ROM after board/disk setup and before execution");
    output_paths.add_input(path,"original DCS ROM");
    auto bytes=read_state_file(path,32768);
    if(!gdl_hardware_attach_dcs_rom(bytes.data(),bytes.size()))
        throw std::runtime_error(std::string("DCS ROM rejected: ")+gdl_hardware_last_error());
    dcs_attached=true;
}
void Machine::set_rtc(const std::string &iso) {
    if(executing)throw std::runtime_error("cannot reseed RTC while the guest executes");
    if(iso.size()!=19||iso[4]!='-'||iso[7]!='-'||iso[10]!='T'||iso[13]!=':'||iso[16]!=':')
        throw std::runtime_error("RTC seed must be YYYY-MM-DDTHH:MM:SS");
    auto number=[&](size_t at,size_t length){unsigned v=0;for(size_t i=at;i<at+length;i++){if(iso[i]<'0'||iso[i]>'9')throw std::runtime_error("RTC seed contains a non-digit");v=v*10+(unsigned)(iso[i]-'0');}return v;};
    unsigned year=number(0,4),month=number(5,2),day=number(8,2),hour=number(11,2),minute=number(14,2),second=number(17,2);
    static constexpr unsigned days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    const bool leap=year%4==0&&(year%100!=0||year%400==0);
    if(!year||month<1||month>12||!day||day>days[month-1]+(month==2&&leap)||hour>23||minute>59||second>59)
        throw std::runtime_error("RTC seed is not a valid Gregorian date/time");
    static constexpr unsigned offsets[]={0,3,2,5,0,3,5,1,4,6,2,4};
    unsigned y=year-(month<3);unsigned weekday=(y+y/4-y/100+y/400+offsets[month-1]+day)%7+1;
    if(!gdl_hardware_set_rtc(year,month,day,weekday,hour,minute,second))
        throw std::runtime_error(std::string("RTC seed rejected: ")+gdl_hardware_last_error());
}
void Machine::load_nvram_image(const std::string &path) {
    if(executing||!hardware_attached)throw std::runtime_error("load NVRAM after disk attachment and before guest execution");
    auto bytes=read_state_file(path,nvram_size);
    if(!gdl_hardware_load_nvram(bytes.data(),bytes.size()))
        throw std::runtime_error(std::string("NVRAM seed rejected: ")+gdl_hardware_last_error());
    nvram_path=path;nvram_file_bytes=std::move(bytes);
    output_paths.add_input(path,"CMOS",true);
}
void Machine::load_rtc_state(const std::string &path) {
    if(executing||!hardware_attached)throw std::runtime_error("load RTC state after disk attachment and before guest execution");
    output_paths.add_input(path,"reference RTC state");
    auto bytes=read_state_file(path,64+nvram_size);
    if(!gdl_hardware_load_rtc_state(bytes.data(),bytes.size()))
        throw std::runtime_error(std::string("RTC state rejected: ")+gdl_hardware_last_error());
}
void Machine::load_uart_state(const std::string &path) {
    if(executing||!hardware_attached)throw std::runtime_error("load idle UART state after disk attachment and before guest execution");
    output_paths.add_input(path,"reference UART state");
    if(!fs::is_regular_file(path))throw std::runtime_error("UART state input must be a regular file");
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    auto length=in.tellg();
    if(!in||length<=0||length>16384)throw std::runtime_error("idle UART state must contain 1 to 16384 bytes");
    std::vector<uint8_t> bytes((size_t)length);in.seekg(0);in.read((char*)bytes.data(),bytes.size());
    if(!in)throw std::runtime_error("cannot read idle UART state");
    if(!gdl_hardware_load_uart_state(bytes.data(),bytes.size()))
        throw std::runtime_error(std::string("UART state rejected: ")+gdl_hardware_last_error());
}
void Machine::save_nvram_image(const std::string &path) {
    if(executing||!hardware_attached)throw std::runtime_error("save NVRAM only when the attached guest is stopped");
    std::vector<uint8_t> bytes(nvram_size);
    if(!gdl_hardware_copy_nvram(bytes.data(),bytes.size()))
        throw std::runtime_error(std::string("NVRAM capture failed: ")+gdl_hardware_last_error());
    save_persistent_image(*this,path,"CMOS",nvram_path,nvram_file_bytes,std::move(bytes));
}
void Machine::load_pic_serial_image(const std::string &path) {
    if(executing||!hardware_attached)throw std::runtime_error("load PIC serial after disk attachment and before guest execution");
    output_paths.add_input(path,"PIC serial");
    auto serial=read_state_file(path,16);std::vector<uint8_t> nvram(256);
    if(!gdl_hardware_copy_pic_nvram(nvram.data(),nvram.size())||
       !gdl_hardware_load_pic_seed(serial.data(),serial.size(),nvram.data(),nvram.size()))
        throw std::runtime_error(std::string("PIC serial seed rejected: ")+gdl_hardware_last_error());
}
void Machine::load_pic_nvram_image(const std::string &path) {
    if(executing||!hardware_attached)throw std::runtime_error("load PIC NVRAM after disk attachment and before guest execution");
    auto bytes=read_state_file(path,256);
    if(!gdl_hardware_load_pic_nvram(bytes.data(),bytes.size()))throw std::runtime_error(std::string("PIC NVRAM seed rejected: ")+gdl_hardware_last_error());
    pic_nvram_path=path;pic_nvram_file_bytes=std::move(bytes);output_paths.add_input(path,"PIC NVRAM",true);
}
void Machine::save_pic_nvram_image(const std::string &path) {
    if(executing||!hardware_attached)throw std::runtime_error("save PIC NVRAM only when the attached guest is stopped");
    std::vector<uint8_t> bytes(256);
    if(!gdl_hardware_copy_pic_nvram(bytes.data(),bytes.size()))throw std::runtime_error(std::string("PIC NVRAM capture failed: ")+gdl_hardware_last_error());
    save_persistent_image(*this,path,"PIC NVRAM",pic_nvram_path,pic_nvram_file_bytes,std::move(bytes));
}
}
