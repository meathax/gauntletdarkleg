#include "state_archive.h"
// Deliberately limited header adapter for the unmodified upstream rasterizer.
#pragma once
#include "emu.h"
namespace voodoo {
class save_proxy {
public:
    gdl::StateArchive& archive;
    explicit save_proxy(gdl::StateArchive& ar):archive(ar){}
    template<class T> void save_item(T& value,const char*) { archive(value); }
};
}
#include "voodoo_regs.h"
#include "arcade_outfits.h"
#include "voodoo_render_portable.h"
