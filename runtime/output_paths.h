#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace gdl {
// Preflight protection for original/reference inputs and colliding host outputs.
// This is an application-level file safety check, not a security sandbox against
// another process changing filesystem links between validation and file open.
class OutputPathGuard {
public:
    // Empty optional input/output paths are ignored. Roles must be nonempty.
    // A replaceable input may be written only by an output with the same role.
    void add_input(std::filesystem::path path, std::string role, bool replaceable=false);
    // Re-declaring the same role and file identity is idempotent, allowing a
    // Machine write to remember an output that the CLI already predeclared.
    void add_output(std::filesystem::path path, std::string role);
    void protect_directory(std::filesystem::path path, std::string role);
    // Validate the whole CLI plan before any output (including settings saves).
    void validate() const;
    // Revalidate immediately before a particular write. Its own declared output
    // of the same role is allowed; other output aliases remain forbidden.
    void validate_output(const std::filesystem::path& path, const std::string& role) const;
private:
    struct Entry { std::filesystem::path path; std::string role; bool replaceable=false; };
    std::vector<Entry> inputs_, outputs_, directories_;
    void validate_against_inputs(const std::filesystem::path&,const std::string&) const;
};
}
