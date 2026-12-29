#include "output_paths.h"
#include <stdexcept>
#include <system_error>
#include <utility>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace gdl {
namespace {
namespace fs=std::filesystem;
std::runtime_error path_error(const std::string& reason,const fs::path& path) {
    const auto utf8=path.u8string();
    return std::runtime_error(reason+": "+std::string(utf8.begin(),utf8.end()));
}
void require_role(const std::string& role) {
    if(role.empty())throw std::invalid_argument("output-path role must not be empty");
}
fs::path normalized(const fs::path& path) {
    std::error_code ec;
    auto absolute=fs::absolute(path,ec);
    if(ec)throw path_error("cannot resolve file path ("+ec.message()+")",path);
    auto canonical=fs::weakly_canonical(absolute,ec);
    if(ec)throw path_error("cannot resolve file aliases ("+ec.message()+")",path);
    canonical=canonical.lexically_normal();
    while(canonical!=canonical.root_path()&&canonical.filename().empty())canonical=canonical.parent_path();
    return canonical;
}
bool component_equal(const fs::path& a,const fs::path& b) {
#ifdef _WIN32
    // Windows ordinary paths are case-insensitive, including a new filename
    // that does not yet exist and therefore cannot be compared by file ID.
    return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_EQUAL;
#else
    return a==b;
#endif
}
bool path_equal(const fs::path& a,const fs::path& b) {
    auto i=a.begin(),j=b.begin();
    for(;i!=a.end()&&j!=b.end();++i,++j)if(!component_equal(*i,*j))return false;
    return i==a.end()&&j==b.end();
}
bool exists_checked(const fs::path& p) {
    std::error_code ec;bool exists=fs::exists(p,ec);
    if(ec)throw path_error("cannot inspect file path ("+ec.message()+")",p);
    return exists;
}
bool same_file(const fs::path& a,const fs::path& b) {
    if(path_equal(normalized(a),normalized(b)))return true;
    if(!exists_checked(a)||!exists_checked(b))return false;
    std::error_code ec;bool same=fs::equivalent(a,b,ec);
    if(ec)throw path_error("cannot compare file identity ("+ec.message()+")",a);
    return same;
}
bool within(const fs::path& child,const fs::path& directory) {
    auto c=child.begin(),d=directory.begin();
    for(;d!=directory.end();++d,++c) {
        if(c==child.end()||!component_equal(*c,*d))return false;
    }
    return true;
}
bool aliases_directory_file(const fs::path& target,const fs::path& directory) {
    if(!exists_checked(target)||!exists_checked(directory))return false;
    std::error_code dir_ec;
    if(!fs::is_directory(directory,dir_ec)||dir_ec)return false;
    // A hard link outside ROMs can name a file stored inside ROMs. Canonical
    // path comparisons cannot detect that; compare file identities as well.
    // Do not follow directory symlinks (which could create traversal cycles).
    const auto target_norm=normalized(target);
    std::error_code ec;fs::recursive_directory_iterator entry(directory,ec),end;
    if(ec)throw path_error("cannot inspect protected directory ("+ec.message()+")",directory);
    while(entry!=end) {
        if(fs::is_regular_file(entry->symlink_status(ec))) {
            if(path_equal(target_norm,normalized(entry->path())))return true;
            std::error_code eq_ec;
            const bool same=fs::equivalent(target,entry->path(),eq_ec);
            if(eq_ec)throw path_error("cannot compare file identity ("+eq_ec.message()+")",target);
            if(same)return true;
        }
        if(ec)throw path_error("cannot inspect protected file ("+ec.message()+")",entry->path());
        entry.increment(ec);
        if(ec)throw path_error("cannot inspect protected directory ("+ec.message()+")",directory);
    }
    return false;
}
void check_output_type(const fs::path& path) {
    std::error_code ec;auto status=fs::symlink_status(path,ec);
    if(ec&&ec!=std::errc::no_such_file_or_directory)
        throw path_error("cannot inspect output target ("+ec.message()+")",path);
    // Reject final symlinks even when dangling: opening one could create a file
    // inside a protected directory that weakly_canonical cannot yet resolve.
    if(fs::is_symlink(status))throw path_error("output target must not be a symbolic link",path);
    if(fs::exists(status)&&!fs::is_regular_file(status))
        throw path_error("output target must be a regular file",path);
}
}

void OutputPathGuard::add_input(fs::path path,std::string role,bool replaceable) {
    require_role(role);if(!path.empty())inputs_.push_back({std::move(path),std::move(role),replaceable});
}
void OutputPathGuard::add_output(fs::path path,std::string role) {
    require_role(role);if(path.empty())return;
    for(const auto& output:outputs_)if(output.role==role&&same_file(path,output.path))return;
    outputs_.push_back({std::move(path),std::move(role),false});
}
void OutputPathGuard::protect_directory(fs::path path,std::string role) {
    require_role(role);
    if(path.empty())throw std::invalid_argument("protected directory path must not be empty");
    const auto norm=normalized(path);
    for(const auto& existing:directories_)if(path_equal(normalized(existing.path),norm))return;
    directories_.push_back({std::move(path),std::move(role),false});
}
void OutputPathGuard::validate_against_inputs(const fs::path& path,const std::string& role) const {
    require_role(role);
    if(path.empty())throw std::invalid_argument("output path must not be empty");
    check_output_type(path);
    const auto canonical=normalized(path);
    for(const auto& directory:directories_)
        if(within(canonical,normalized(directory.path))||aliases_directory_file(path,directory.path))
            throw path_error(role+" output names a file in protected "+directory.role,path);
    for(const auto& input:inputs_)if(same_file(path,input.path)) {
        if(!input.replaceable||input.role!=role)
            throw path_error(role+" output would overwrite "+(input.replaceable?"another persistence input: ":"immutable input: ")+input.role,path);
    }
}
void OutputPathGuard::validate() const {
    for(size_t i=0;i<outputs_.size();++i) {
        const auto& output=outputs_[i];validate_against_inputs(output.path,output.role);
        for(size_t j=0;j<i;++j)if(same_file(output.path,outputs_[j].path))
            throw path_error(output.role+" output collides with "+outputs_[j].role+" output",output.path);
    }
}
void OutputPathGuard::validate_output(const fs::path& path,const std::string& role) const {
    validate_against_inputs(path,role);
    for(const auto& output:outputs_)if(output.role!=role&&same_file(path,output.path))
        throw path_error(role+" output collides with "+output.role+" output",path);
}
}
