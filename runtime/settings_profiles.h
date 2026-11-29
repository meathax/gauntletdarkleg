#ifndef GDL_SETTINGS_PROFILES_H
#define GDL_SETTINGS_PROFILES_H
// Named settings profiles ("Couch TV", "Desk"; agent options_extras, 2026-11-26). Each profile is one settings file
// beside the player's settings file, named gdl_profile.<slug>.ini, whose first line is "# GDL settings profile: NAME";
// the rest is an ordinary settings file (PcSettings::save), so every option, control and binding is in it. A profile
// holds settings only: lines of other builds (unknown_keys) and the quality detection state are never written into it,
// and PcSettings has no passwords or game credentials. Writes are atomic (temporary file, then rename).
#include "settings.h"
#include <string>
#include <vector>

namespace gdl {
struct SettingsProfile {
    std::string name,path;  // display name, file
    std::string error;      // non-empty: the file could not be read (bad file); it is listed but cannot be used
};
class ProfileStore {
public:
    // `settings_file`: the player's settings file; the profiles live in its folder. Empty: no profiles.
    explicit ProfileStore(std::string settings_file);
    bool available()const{return !folder_.empty();}
    const std::string &folder()const{return folder_;}
    // Profiles sorted by name (case-insensitive). Unreadable files are listed with `error` set.
    std::vector<SettingsProfile> list()const;
    // Throws std::invalid_argument for a bad name (empty, longer than 32, control characters, only dots/spaces),
    // std::runtime_error for an I/O failure or (create=true) a profile of that name that exists already.
    void save(const std::string &name,const PcSettings &settings,bool overwrite=false)const;
    PcSettings load(const std::string &name)const;     // throws when missing or unreadable
    void rename(const std::string &from,const std::string &to)const;
    void remove(const std::string &name)const;
    bool exists(const std::string &name)const;
    // The name with surrounding spaces removed, or throws std::invalid_argument with the reason.
    static std::string clean_name(const std::string &name);
    // File-name part for a name: lower-case letters, digits and '-', other runs become '-'; never empty.
    static std::string slug(const std::string &name);
    // What a profile stores of `settings` (no unknown keys; quality_source left as the session has it on load).
    static PcSettings stored_part(const PcSettings &settings);
    // True when `settings` holds the same options as `profile` (stored parts equal).
    static bool same(const PcSettings &settings,const PcSettings &profile);
private:
    std::string folder_;
    std::string path_of(const std::string &name)const;
};
}
#endif
