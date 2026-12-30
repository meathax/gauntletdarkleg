"""Generate named, auditable device-method excerpts from pinned MAME 0.289.

The upstream files remain byte-identical. The RGB/polygon files compile directly.
Device excerpts change their owning class name and define the pinned x86-64
setup conversion/subpixel results without C++ undefined behavior. A generated
raster copy replaces three unaligned uint64 accesses with memcpy.
"""
from pathlib import Path
import argparse
import hashlib
import json
import os
import re


DEVICE1 = ['reg_passive_w','reg_fpassive_4_w','reg_fpassive_12_w',
    'reg_starts_w','reg_startt_w','reg_dsdx_w','reg_dtdx_w','reg_dsdy_w','reg_dtdy_w',
    'reg_fstarts_w','reg_fstartt_w','reg_fdsdx_w','reg_fdtdx_w','reg_fdsdy_w','reg_fdtdy_w',
    'reg_startw_w','reg_dwdx_w','reg_dwdy_w','reg_fstartw_w','reg_fdwdx_w','reg_fdwdy_w',
    'reg_triangle_w','reg_nop_w','reg_fastfill_w','reg_fogtable_w','reg_texture_w',
    'reg_palette_w','recompute_video_memory_common','triangle',
    'internal_lfb_r','internal_lfb_w','expand_lfb_data','internal_texture_w',
    'draw_buffer_indirect','lfb_buffer_indirect','accumulate_statistics','update_statistics','reset_counters']
DEVICE2 = ['reg_sargb_w','recompute_video_memory','begin_triangle','draw_triangle','setup_and_draw_triangle']


OUTPUT_NAMES=('voodoo_tables.h','voodoo_tables.inc','voodoo_methods.inc',
    'voodoo_declarations.h','voodoo_readers.h','voodoo_excerpts.json',
    'voodoo_render_portable.cpp','voodoo_render_portable.h','voodoo_portability.json')


def validate_output(vendor, output, project_roots):
    """Reject source/assets aliases before creating or truncating any output.

    This protects a cooperative build operation, not a racing external process.
    All tests of unsafe names use disposable temporary files.
    """
    protected=[vendor.resolve()]
    for root in project_roots:
        protected.extend([(root/'roms').resolve(),(root/'extract').resolve()])
    targets=[output/name for name in OUTPUT_NAMES]
    identities=set()
    for directory in protected:
        if directory.exists():
            for base,dirs,files in os.walk(directory,followlinks=False):
                for name in files:
                    path=Path(base)/name
                    if path.is_file():
                        st=path.stat();identities.add((st.st_dev,st.st_ino))
    outputs_seen=set()
    for path in targets:
        canonical=path.resolve()
        if any(canonical==directory or directory in canonical.parents for directory in protected):
            raise ValueError(f'Generated output is inside protected source/assets: {path}')
        if path.is_symlink():raise ValueError(f'Generated output must not be a symbolic link: {path}')
        if path.exists():
            if not path.is_file():raise ValueError(f'Generated output must be a regular file: {path}')
            st=path.stat();identity=(st.st_dev,st.st_ino)
            if identity in identities:raise ValueError(f'Generated output aliases protected source/assets: {path}')
            if identity in outputs_seen:raise ValueError(f'Generated outputs alias the same file: {path}')
            outputs_seen.add(identity)


def function(text, name):
    match = re.search(r'^([^\n]*\b' + re.escape(name) + r'\([^\n]*\)(?:\s*:\s*\n[^\{]*)?\s*\{)', text, re.M)
    if not match:
        raise ValueError(f'Cannot locate pinned function {name}')
    # MAME's top-level function closes at column zero; nested blocks are indented.
    end = text.index('\n}', match.end()) + 2
    return text[match.start():end]+'\n', text[:match.start()].count('\n')+1


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--vendor',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    manifest=json.loads((args.vendor/'manifest.json').read_text())
    for entry in manifest['files']:
        path=args.vendor/entry['vendored_path']
        if hashlib.sha256(path.read_bytes()).hexdigest()!=entry['sha256']:
            raise ValueError(f'Pinned MAME source changed: {path}')
    validate_output(args.vendor,args.output,[Path(__file__).resolve().parents[1],Path.cwd()])
    args.output.mkdir(parents=True,exist_ok=True)
    source={name:(args.vendor/'reference'/name).read_text() for name in ['voodoo.cpp','voodoo.h','voodoo_2.cpp','voodoo_2.h']}
    provenance=[]
    setup_changes=[]
    def extract(file,name,device=False):
        value,line=function(source[file],name)
        provenance.append({'source':file,'function':name,'line':line,'sha256':hashlib.sha256(value.encode()).hexdigest()})
        if device:
            value=value.replace('voodoo_1_device::','VoodooRaster::Impl::').replace('voodoo_2_device::','VoodooRaster::Impl::')
        if name=='voodoo_2_device::setup_and_draw_triangle':
            for token,replacement,expected in [('s32(', 'setup_math::to_s32(',15),('s64(', 'setup_math::to_s64(',21)]:
                count=value.count(token)
                if count!=expected:raise ValueError(f'Pinned setup cast count changed: {token}: {count}')
                value=value.replace(token,replacement)
                setup_changes.append({'function':name,'old':token,'new':replacement,'count':count})
        if name=='voodoo_1_device::triangle':
            for field,gx,gy in [('startr','drdx','drdy'),('startg','dgdx','dgdy'),('startb','dbdx','dbdy'),('starta','dadx','dady'),('startz','dzdx','dzdy'),('startw','dwdx','dwdy')]:
                old=f'poly.{field} += (dy * poly.{gy} + dx * poly.{gx}) >> 4'
                new=f'poly.{field} = setup_math::subpixel(poly.{field}, dx, dy, poly.{gx}, poly.{gy})'
                if value.count(old)!=1:raise ValueError('Pinned polygon subpixel expression changed')
                value=value.replace(old,new);setup_changes.append({'function':name,'old':old,'new':new,'count':1})
            for tmu in ('tmu0regs','tmu1regs'):
                for field,gx,gy in [('start_w','dw_dx','dw_dy'),('start_s','ds_dx','ds_dy'),('start_t','dt_dx','dt_dy')]:
                    old=f'{tmu}.{field}() + ((dy * {tmu}.{gy}() + dx * {tmu}.{gx}()) >> 4)'
                    new=f'setup_math::subpixel({tmu}.{field}(), dx, dy, {tmu}.{gx}(), {tmu}.{gy}())'
                    if value.count(old)!=1:raise ValueError('Pinned TMU subpixel expression changed')
                    value=value.replace(old,new);setup_changes.append({'function':name,'old':old,'new':new,'count':1})
            # A count-only triangle never reads its textures (RasterRenderer::texels_needed): do not build their tables.
            # The TMU stays dirty, so the next triangle or texture download that does read them prepares it then.
            for unit in (0,1):
                old=f'poly.tex{unit} = &m_tmu[{unit}].prepare_texture(*m_renderer.get());'
                new=f'poly.tex{unit} = m_renderer->texels_needed() ? &m_tmu[{unit}].prepare_texture(*m_renderer.get()) : nullptr;'
                if value.count(old)!=1:raise ValueError('Pinned triangle texture preparation changed')
                value=value.replace(old,new);setup_changes.append({'function':name,'old':old,'new':new,'count':1,'purpose':'No texture tables for count-only triangles.'})
        note='owner-name adaptation only'
        if name in ('voodoo_2_device::setup_and_draw_triangle','voodoo_1_device::triangle'):
            note='owner-name and defined setup-math adaptation; see voodoo_portability.json'
        return f'// {file}:{line}; upstream method, {note}.\n'+value+'\n'
    header=source['voodoo.h']
    start=header.index('struct shared_tables\n')
    end=header.index('// ======================> memory_fifo',start)
    classes=header[start:end]
    h2=source['voodoo_2.h'];start=h2.index('struct setup_vertex\n');end=h2.index('\n};',start)+3
    (args.output/'voodoo_tables.h').write_text('// Derived from BSD-3-Clause MAME0.289, Aaron Giles.\nnamespace voodoo {\n'+classes+h2[start:end]+'\n}\n')
    tables='// Derived from BSD-3-Clause MAME0.289, Aaron Giles.\nnamespace voodoo {\n'
    for name in ['shared_tables::shared_tables','tmu_state::tmu_state','tmu_state::init','tmu_state::post_load','tmu_state::ncc_w','tmu_state::prepare_texture']:
        tables+=extract('voodoo.cpp',name)
    alias_start=source['voodoo.cpp'].index('u8 const voodoo_regs::s_alias_map[0x40] =')
    alias_end=source['voodoo.cpp'].index('\n};',alias_start)+3
    alias=source['voodoo.cpp'][alias_start:alias_end]+'\n'
    provenance.append({'source':'voodoo.cpp','function':'voodoo_regs::s_alias_map','line':source['voodoo.cpp'][:alias_start].count('\n')+1,'sha256':hashlib.sha256(alias.encode()).hexdigest()})
    tables+=alias+'}\n' 
    (args.output/'voodoo_tables.inc').write_text(tables)
    methods='// Derived from BSD-3-Clause MAME0.289, Aaron Giles.\n'
    for name in ['float_to_int32','float_to_int64']:
        methods+=extract('voodoo.cpp',name)
    declarations=[]
    for file,owner,names in [('voodoo.cpp','voodoo_1_device',DEVICE1),('voodoo_2.cpp','voodoo_2_device',DEVICE2)]:
        for name in names:
            value=extract(file,owner+'::'+name,True)
            methods+=value
            raw,_=function(source[file],owner+'::'+name)
            declarations.append(raw[:raw.index('{')].strip().replace(owner+'::','')+';')
    (args.output/'voodoo_methods.inc').write_text(methods)
    (args.output/'voodoo_declarations.h').write_text('\n'.join(declarations)+'\n')
    readers=['invalid']*256
    for match in re.finditer(r'REGISTER_ENTRY\(\w+,\s*(\w+),[^\n]*//\s*([0-9a-fA-F]{3})\b',source['voodoo_2.cpp']):
        readers[int(match[2],16)//4]=match[1]
    (args.output/'voodoo_readers.h').write_text('static constexpr const char* raster_readers[256]={\n'+','.join(json.dumps(s) for s in readers)+'\n};\n')
    render=(args.vendor/'upstream/voodoo_render.cpp').read_text()
    replacements=[('u64 expanded = *(u64 *)ditherow;', 'u64 expanded; std::memcpy(&expanded, ditherow, sizeof(expanded));',1),
                  ('*(u64 *)&dest[x] = expanded;', 'std::memcpy(&dest[x], &expanded, sizeof(expanded));',2)]
    changes=[]
    # A queued polygon carries the outfit selected at submission, never a pointer to mutable TMU state.
    header=(args.vendor/'upstream/voodoo_render.h').read_text()
    old='struct poly_data\n{\n'
    new=old+'\tconst gdl::outfits::Image *outfit[2] = {};\n'
    if header.count(old)!=1:raise ValueError('Pinned polygon data declaration changed')
    (args.output/'voodoo_render_portable.h').write_text(header.replace(old,new))
    changes.append({'source':'upstream/voodoo_render.h','old':old,'new':new,'count':1,'purpose':'Optional host outfit images for the two texture units.'})
    for old,new,count in replacements:
        if render.count(old)!=count:raise ValueError('Pinned unaligned-access pattern changed')
        changes.append({'old':old,'new':new,'count':count})
        render=render.replace(old,new)
    # Runtime-owned global raster devices may drain queued work during C++ static
    # teardown. Keep the upstream dither tables alive until after ordinary
    # namespace-global devices by constructing their smart pointers first.
    old=('std::unique_ptr<u8[]> dither_helper::s_dither4_lookup;\n'
         'std::unique_ptr<u8[]> dither_helper::s_dither2_lookup;\n'
         'std::unique_ptr<u8[]> dither_helper::s_nodither_lookup;')
    new=('#if defined(__linux__) && (defined(__GNUC__) || defined(__clang__))\n'
         '__attribute__((init_priority(101)))\n'
         '#endif\n'
         'std::unique_ptr<u8[]> dither_helper::s_dither4_lookup;\n'
         '#if defined(__linux__) && (defined(__GNUC__) || defined(__clang__))\n'
         '__attribute__((init_priority(101)))\n'
         '#endif\n'
         'std::unique_ptr<u8[]> dither_helper::s_dither2_lookup;\n'
         '#if defined(__linux__) && (defined(__GNUC__) || defined(__clang__))\n'
         '__attribute__((init_priority(101)))\n'
         '#endif\n'
         'std::unique_ptr<u8[]> dither_helper::s_nodither_lookup;')
    if render.count(old)!=1:raise ValueError('Pinned dither static definitions changed')
    render=render.replace(old,new)
    changes.append({'old':old,'new':new,'count':1,'purpose':'Keep MAME dither-table storage alive through namespace-global raster teardown on GCC/Clang.'})
    old='\t// get pointers to the target buffer and depth buffer\n'
    new=('\t// Empty spans have already received the original pixels-in/clipping\n'
         '\t// accounting. Preserve scanline statistics, then avoid computing\n'
         '\t// unused parameters (whose integer-indefinite gradients can overflow).\n'
         '\tif (startx >= stopx)\n'
         '\t{\n\t\tpoly.info->scanlines++;\n\t\treturn;\n\t}\n\n'+old)
    if render.count(old)!=1:raise ValueError('Pinned empty-scanline insertion point changed')
    render=render.replace(old,new)
    changes.append({'old':old,'new':new,'count':1,'purpose':'Preserve all empty-span effects without evaluating unused overflowing parameter arithmetic.'})
    # Host parallelism uses the original bucket dependencies. Only the
    # diagnostic scanline counter is shared across buckets. It is unused when
    # logging is disabled; avoid the contended atomic entirely in that build.
    old='poly.info->scanlines++;'
    new='if constexpr (LOG_RASTERIZERS) gdl::graphics::raster_work::record_scanline(poly.info->scanlines);'
    if render.count(old)!=2:raise ValueError('Pinned scanline counter pattern changed')
    render=render.replace(old,new)
    changes.append({'old':old,'new':new,'count':2,'purpose':'Race-free diagnostic counter only when rasterizer logging is enabled.'})
    old='result.bilinear_filter_rgbaint(texel0, texel1, texel2, texel3, sfrac, tfrac);'
    new='''#if defined(__SSE2__)
        const auto lanes = gdl::graphics::bilinear_channels(texel0, texel1, texel2, texel3, sfrac, tfrac);
        result.set(_mm_extract_epi16(lanes, 6), _mm_extract_epi16(lanes, 4),
                   _mm_extract_epi16(lanes, 2), _mm_cvtsi128_si32(lanes));
#else
        '''+old+'''
#endif'''
    if render.count(old)!=1:raise ValueError('Pinned bilinear sample changed')
    render=render.replace(old,new)
    changes.append({'old':old,'new':new,'count':1,'purpose':'Inline x86 bilinear filtering with the pinned rounding order.'})
    # Optional filtering belongs to this generated host copy; vendored source
    # and the default exact sampler are unchanged.
    old='inline rgbaint_t ATTR_FORCE_INLINE rasterizer_texture::combine_texture('
    new='#include "anisotropic.inc"\n#include "outfit_sample.inc"\n\n'+old
    if render.count(old)!=1:raise ValueError('Pinned optional sampler insertion point changed')
    render=render.replace(old,new)
    changes.append({'old':old,'new':new,'count':1,'purpose':'Opt-in derivative-based anisotropic texture sampling.'})
    old='\tthread_stats_block &threadstats = m_thread_stats[threadid];'
    new=old+'\n\tconst unsigned gdl_anisotropy=gdl::graphics::raster_work::active_anisotropy;'
    new+='\n\tgdl_scanline_filter gdl_filter0, gdl_filter1;'
    if render.count(old)!=2:raise ValueError('Pinned raster thread context pattern changed')
    render=render.replace(old,new)
    changes.append({'old':old,'new':new,'count':2})
    for unit in (0,1):
        old=f'poly.tex{unit}->fetch_texel(texmode{unit}, dither, x, iters{unit}, itert{unit}, iterw{unit}, lod{unit}, m_bilinear_mask)'
        new=(f'(gdl_anisotropy>1 ? gdl_fetch_anisotropic(*poly.tex{unit}, texmode{unit}, dither, x, '
             f'iters{unit}, itert{unit}, iterw{unit}, lod{unit}, m_bilinear_mask, '
             f'double(poly.ds{unit}dx), double(poly.ds{unit}dy), double(poly.dt{unit}dx), double(poly.dt{unit}dy), '
             f'double(poly.dw{unit}dx), double(poly.dw{unit}dy), gdl_anisotropy, gdl_filter{unit}) : '+old+')')
        if render.count(old)!=1:raise ValueError('Pinned texture sampling call changed')
        render=render.replace(old,new)
        changes.append({'old':old,'new':new,'count':1,'purpose':'Keep original sampler at1x; use true texture footprint at2/4/8/16x.'})
        old=f'rgbaint_t texel_t{unit} = {new};'
        new=old+f'\n\t\t\t\tif (poly.outfit[{unit}]) gdl_outfit_rgb(*poly.outfit[{unit}], texel_t{unit}, texmode{unit}, iters{unit}, itert{unit}, iterw{unit}, lodbase{unit});'
        if render.count(old)!=1:raise ValueError('Pinned texture combine input changed')
        render=render.replace(old,new)
        changes.append({'old':old,'new':new,'count':1,'purpose':'Use matched HD outfit colour before TMU combine, keeping arcade alpha.'})
    # The two most frequent Linux rasterizers have both TMUs enabled but
    # TMU0 just forwards TMU1. Keep the original lookup key (including the
    # TMU0 state) and specialize only the scanline callback, never live modes.
    old='#define RASTERIZER(generic, fbzcp, alpha, fog, fbz, tex0, tex1)'
    new='''static constexpr u32 gdl_raster_flags(u32 flags, u32 tex0)
{
    // In mode 9 all combine bits are zero, for RGB and alpha alike:
    // (other * ((0 ^ 255) + 1) >> 8) + 0 == other. No config override.
    // The exact flags exclude TMU0 local identity (also normalized to zero
    // equation bits), and TMU1 already supplies a bounded RGBA texel.
    constexpr u32 both = rasterizer_params::GENERIC_TEX0 | rasterizer_params::GENERIC_TEX1
                       | rasterizer_params::GENERIC_TEX1_IDENTITY;
    return flags == both && tex0 == 9 ? flags & ~rasterizer_params::GENERIC_TEX0 : flags;
}

'''+old
    if render.count(old)!=1:raise ValueError('Pinned rasterizer macro changed')
    render=render.replace(old,new)
    changes.append({'old':old,'new':new,'count':1,'purpose':'Identify exact TMU0 pass-through states.'})
    old='&voodoo_renderer::rasterizer<generic, fbzcp, fbz, alpha, fog, tex0, tex1>'
    new=old.replace('<generic,','<gdl_raster_flags(generic, tex0),')
    if render.count(old)!=1:raise ValueError('Pinned rasterizer callback changed')
    render=render.replace(old,new)
    changes.append({'old':old,'new':new,'count':1,'purpose':'Skip unused TMU0 sample, optional filtering and gradients in pass-through callbacks.'})
    # Measured GDL states use the same exact template as upstream predefinitions.
    # Keep the additions outside the immutable vendor tree and retain fallback.
    old='static_rasterizer_info s_predef_raster_table[] =\n{\n'
    new=old+'#include "gauntdl_rasterizers.inc"\n'
    if render.count(old)!=1:raise ValueError('Pinned rasterizer table insertion point changed')
    render=render.replace(old,new)
    changes.append({'old':old,'new':new,'count':1,'purpose':'Exact-match templates for the measured GDL states; see runtime/voodoo_compat/gauntdl_rasterizers.inc for provenance.'})
    (args.output/'voodoo_render_portable.cpp').write_text(render)
    (args.output/'voodoo_portability.json').write_text(json.dumps({'source':'upstream/voodoo_render.cpp','changes':changes,'setup_changes':setup_changes,'purpose':'Avoid unaligned u64 accesses and undefined setup casts/signed overflow; preserve pinned binary results.','setup_reference':'build/reference/voodoo_degenerate_v2'},indent=2)+'\n')
    (args.output/'voodoo_excerpts.json').write_text(json.dumps({'source_manifest':str(args.vendor/'manifest.json'),'excerpts':provenance},indent=2)+'\n')
    print(f'Prepared {len(provenance)} auditable Voodoo method excerpts')


if __name__=='__main__':main()
