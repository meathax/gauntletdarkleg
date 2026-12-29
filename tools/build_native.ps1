param(
    [switch]$Headless,
    [switch]$SkipTests,
    [switch]$RecompilerOnly,
    [switch]$ThinLto,
    [int]$Jobs = 12,
    [string]$Toolchain = $env:GDL_CLANG_BIN,
    [string]$BuildRoot = '',
    [string]$CTest = $env:GDL_CTEST
)
$ErrorActionPreference = 'Stop'
$GdlRoot = Split-Path -Parent $PSScriptRoot
$DefaultBuildRoot = Join-Path $GdlRoot 'build'
if (-not $BuildRoot) { $BuildRoot = $DefaultBuildRoot }
elseif (-not [IO.Path]::IsPathRooted($BuildRoot)) { $BuildRoot = Join-Path $GdlRoot $BuildRoot }
$BuildRoot = [IO.Path]::GetFullPath($BuildRoot)
$RecompilerBuild = Join-Path $BuildRoot 'n64recomp'
$NativeBuild = Join-Path $BuildRoot 'native'
$Vendor = Join-Path $GdlRoot 'third_party\N64Recomp'
$SdlVendor = Join-Path $GdlRoot 'third_party\SDL3'
$Patch = Join-Path $GdlRoot 'patches\n64recomp-vegas-r5000.patch'
if ($Jobs -lt 1 -or $Jobs -gt 64) { throw 'Jobs must be between 1 and 64.' }

function Read-CacheValue([string]$Cache, [string]$Key) {
    if (-not (Test-Path -LiteralPath $Cache)) { return '' }
    $Match = [regex]::Match((Get-Content -LiteralPath $Cache -Raw), '(?m)^' + [regex]::Escape($Key) + ':[^=]+=(.*)$')
    if ($Match.Success) { return $Match.Groups[1].Value.Trim() }
    return ''
}
function Resolve-Tool([string]$Name, [string[]]$Candidates) {
    foreach ($Candidate in $Candidates) {
        if ($Candidate -and (Test-Path -LiteralPath $Candidate -PathType Leaf)) { return [IO.Path]::GetFullPath($Candidate) }
    }
    $Command = Get-Command $Name -ErrorAction SilentlyContinue
    if ($Command) { return $Command.Source }
    throw "Required executable $Name was not found. Install it or supply the documented explicit tool path."
}
function Invoke-Checked([string]$Executable, [string[]]$Arguments, [string]$FailureMessage) {
    # Windows PowerShell wraps redirected native stderr as ErrorRecords, even
    # for successful tools such as the translator. The process exit code is
    # authoritative; retain diagnostics and restore strict script errors.
    $NativeErrorAction = $ErrorActionPreference
    $NativeExitCode = $null
    try {
        $ErrorActionPreference = 'Continue'
        $global:LASTEXITCODE = $null
        & $Executable @Arguments
        $NativeExitCode = $global:LASTEXITCODE
    }
    finally { $ErrorActionPreference = $NativeErrorAction }
    if ($null -eq $NativeExitCode) { throw "$FailureMessage (process did not start)" }
    if ($NativeExitCode -ne 0) { throw "$FailureMessage (exit $NativeExitCode)" }
}
function Check-Cache([string]$Directory, [string]$Source, [string]$Compiler) {
    $Cache = Join-Path $Directory 'CMakeCache.txt'
    if (-not (Test-Path -LiteralPath $Cache)) { return }
    $CachedSource = Read-CacheValue $Cache 'CMAKE_HOME_DIRECTORY'
    $CachedCompiler = Read-CacheValue $Cache 'CMAKE_CXX_COMPILER'
    $Generator = Read-CacheValue $Cache 'CMAKE_GENERATOR'
    if (($CachedSource -and [IO.Path]::GetFullPath($CachedSource) -ine [IO.Path]::GetFullPath($Source)) -or
        ($CachedCompiler -and [IO.Path]::GetFullPath($CachedCompiler) -ine [IO.Path]::GetFullPath($Compiler)) -or
        ($Generator -and $Generator -ne 'Ninja')) {
        throw "Existing cache $Cache uses a different source/compiler/generator. Select a new -BuildRoot; this script never deletes a cache."
    }
}

function Install-GdlRuntimeDlls([string]$Image, [string]$RuntimeToolchain, [string]$Python) {
    # Inspect actual PE imports, including recursive/delay dependencies. Do not
    # require LLVM DLLs for a binary that does not import them. Keep the helper
    # private and transient; only the receipt/backups live beside build outputs.
    $GdlRuntimeHelperDirectory = Join-Path (Split-Path -Parent $Image) ('.gdl-runtime-helper-' + [Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $GdlRuntimeHelperDirectory | Out-Null
    $GdlRuntimeHelper = Join-Path $GdlRuntimeHelperDirectory 'package.py'
    $GdlRuntimeCode = @'
from collections import deque
from pathlib import Path
import datetime, hashlib, json, os, shutil, stat, struct, sys, tempfile

image, toolchain = (Path(a).resolve() for a in sys.argv[1:])
destination = image.parent

def regular(path):
    try:
        info = path.lstat()
    except FileNotFoundError:
        return False
    if not stat.S_ISREG(info.st_mode) or getattr(info, 'st_file_attributes', 0) & 0x400:
        raise RuntimeError('runtime package path must be a regular, non-linked file: ' + str(path))
    return True

def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()

def pe_details(path):
    data = path.read_bytes()
    if data[:2] != b'MZ':
        raise RuntimeError('not a PE image: ' + str(path))
    pe = struct.unpack_from('<I', data, 0x3c)[0]
    if data[pe:pe + 4] != b'PE\0\0':
        raise RuntimeError('invalid PE signature: ' + str(path))
    count, = struct.unpack_from('<H', data, pe + 6)
    optional_size, = struct.unpack_from('<H', data, pe + 20)
    optional = pe + 24
    magic, = struct.unpack_from('<H', data, optional)
    if magic not in (0x10b, 0x20b) or count > 512:
        raise RuntimeError('unsupported PE layout: ' + str(path))
    directory = optional + (112 if magic == 0x20b else 96)
    directory_count, = struct.unpack_from('<I', data, directory - 4)
    image_base, = struct.unpack_from('<Q' if magic == 0x20b else '<I', data, optional + (24 if magic == 0x20b else 28))
    header_size, = struct.unpack_from('<I', data, optional + 60)
    sections = [struct.unpack_from('<IIII', data, optional + optional_size + 40 * i + 8) for i in range(count)]
    def offset(rva):
        if rva < header_size and rva < len(data):
            return rva
        for virtual_size, address, raw_size, raw in sections:
            if address <= rva < address + max(virtual_size, raw_size):
                result = raw + rva - address
                if result < len(data):
                    return result
        raise RuntimeError('invalid PE RVA in ' + str(path))
    regular_names, delay_names = [], []
    for index, descriptor_size, name_field in ((1, 20, 12), (13, 32, 4)):
        if directory_count <= index:
            continue
        rva, size = struct.unpack_from('<II', data, directory + index * 8)
        if not rva:
            continue
        at = offset(rva)
        for entry in range(4096):
            fields = struct.unpack_from('<' + 'I' * (descriptor_size // 4), data, at)
            if not any(fields):
                break
            name_rva, = struct.unpack_from('<I', data, at + name_field)
            if index == 13 and not fields[0] & 1:
                name_rva -= image_base
            start = offset(name_rva)
            end = data.index(0, start, min(start + 261, len(data)))
            name = data[start:end].decode('ascii')
            if not name.lower().endswith('.dll') or Path(name).name != name or '/' in name or '\\' in name or ':' in name:
                raise RuntimeError('invalid DLL import name in ' + str(path))
            (delay_names if index == 13 else regular_names).append(name)
            at += descriptor_size
        else:
            raise RuntimeError('unbounded PE import table in ' + str(path))
    return hashlib.sha256(data).hexdigest(), regular_names, delay_names

if os.name != 'nt':
    raise RuntimeError('native Windows PE packaging requires Windows file replacement semantics')
regular(image)
image_hash, regular_imports, delay_imports = pe_details(image)
pending = deque((name, True) for name in regular_imports)
pending.extend((name, False) for name in delay_imports)
visited_required, visited_optional, files = set(), set(), []
optional_delay_imports = {'xaudio2_9redist.dll'}
system = Path(os.environ['SystemRoot']) / 'System32'
def plan_file(source, name, source_hash, kind):
    target = destination / name
    previous = digest(target) if regular(target) else None
    files.append({'name': name, 'kind': kind, 'source': str(source), 'destination': str(target),
                  'sha256': source_hash, 'previous_sha256': previous,
                  'action': 'unchanged' if previous == source_hash else 'replace' if previous else 'create',
                  'backup': None, 'backup_sha256': None, 'status': 'planned'})

while pending:
    name, required = pending.popleft()
    key = name.casefold()
    if key in visited_required or (not required and key in visited_optional):
        continue
    (visited_required if required else visited_optional).add(key)
    if key.startswith(('api-ms-', 'ext-ms-')):
        continue
    if not required and key in optional_delay_imports:
        continue
    # CMake post-build rules may stage SDK runtimes (for example EOS) beside
    # the executable. Those files are authoritative build outputs, not
    # toolchain redistributables, and must remain discoverable here.
    source = destination / name
    if not regular(source):
        source = toolchain / name
    if not regular(source):
        if (system / name).is_file():
            continue
        raise RuntimeError('runtime DLL import not found in the selected toolchain or Windows: ' + name)
    source_hash, regular_dependencies, delay_dependencies = pe_details(source)
    pending.extend((name, True) for name in regular_dependencies)
    pending.extend((name, False) for name in delay_dependencies)
    plan_file(source, name, source_hash, 'runtime_dll')
if any(item['name'].casefold() in ('libc++.dll', 'libunwind.dll') for item in files):
    # Redistribute the exact licenses supplied with the selected LLVM/MinGW
    # runtime. Their publication has the same verification and rollback rules.
    for relative, name in (
            ('LICENSE.TXT', 'LLVM_Runtime_LICENSE.txt'),
            ('x86_64-w64-mingw32/share/mingw32/COPYING.MinGW-w64-runtime.txt', 'MinGW_Runtime_LICENSE.txt')):
        source = toolchain.parent / relative
        if not regular(source):
            raise RuntimeError('required runtime license not found in the selected toolchain: ' + str(source))
        plan_file(source, name, digest(source), 'runtime_license')
if digest(image) != image_hash:
    raise RuntimeError('native executable changed during dependency inspection')
if not files:
    print(json.dumps({'manifest_path': None, 'manifest_sha256': None, 'files': []}))
    sys.exit(0)

package = Path(tempfile.mkdtemp(prefix='.gdl-runtime-package-', dir=destination))
receipt = package / 'manifest.json'
manifest = {'schema': 'GDL_RUNTIME_DLLS_V1', 'created_utc': datetime.datetime.now(datetime.timezone.utc).isoformat(),
            'executable': str(image), 'executable_sha256': image_hash, 'toolchain': str(toolchain),
            'status': 'staging', 'files': files}
def save_receipt():
    temporary = package / 'manifest.json.new'
    temporary.write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    os.replace(temporary, receipt)
def copy_verified(source, target, expected):
    with source.open('rb') as incoming, target.open('xb') as outgoing:
        shutil.copyfileobj(incoming, outgoing)
        outgoing.flush()
        os.fsync(outgoing.fileno())
    if digest(target) != expected or digest(source) != expected:
        raise RuntimeError('runtime package source changed or copy verification failed: ' + str(source))
def current_hash(target):
    return digest(target) if regular(target) else None

committed = []
try:
    save_receipt()
    # Stage and verify every dependency and license before publishing any file.
    for item in files:
        if item['action'] == 'unchanged':
            continue
        copy_verified(Path(item['source']), package / (item['name'] + '.new'), item['sha256'])
        if item['previous_sha256']:
            backup = package / (item['name'] + '.previous')
            copy_verified(Path(item['destination']), backup, item['previous_sha256'])
            item['backup'], item['backup_sha256'] = str(backup), item['previous_sha256']
    manifest['status'] = 'publishing'
    save_receipt()
    if digest(image) != image_hash:
        raise RuntimeError('native executable changed before runtime package publication')
    for item in files:
        target = Path(item['destination'])
        if current_hash(target) != item['previous_sha256']:
            raise RuntimeError('runtime package destination changed during packaging: ' + str(target))
        if digest(Path(item['source'])) != item['sha256']:
            raise RuntimeError('toolchain runtime file changed during packaging: ' + item['source'])
        if item['action'] != 'unchanged':
            staged = package / (item['name'] + '.new')
            if item['action'] == 'create':
                os.rename(staged, target)  # On Windows this refuses an existing target.
            else:
                os.replace(staged, target)  # Same-volume atomic replacement; verified backup retained.
            committed.append(item)
        if digest(target) != item['sha256']:
            raise RuntimeError('published runtime file failed verification: ' + str(target))
        item['status'] = 'verified'
    manifest['status'] = 'complete'
    save_receipt()
except BaseException as error:
    manifest['status'], manifest['error'] = 'failed', str(error)
    manifest['rollback_errors'] = []
    for item in reversed(committed):
        try:
            target = Path(item['destination'])
            if current_hash(target) != item['sha256']:
                raise RuntimeError('destination changed after publication; preserving concurrent change: ' + str(target))
            if item['previous_sha256']:
                restored = package / (item['name'] + '.rollback')
                copy_verified(Path(item['backup']), restored, item['previous_sha256'])
                os.replace(restored, target)
                if digest(target) != item['previous_sha256']:
                    raise RuntimeError('runtime package rollback hash differs: ' + str(target))
            else:
                target.unlink()
            item['status'] = 'rolled_back'
        except BaseException as rollback:
            manifest['rollback_errors'].append(str(rollback))
    save_receipt()
    raise RuntimeError('runtime package failed; receipt/backups: ' + str(receipt)) from error
print(json.dumps({'manifest_path': str(receipt), 'manifest_sha256': digest(receipt), 'files': files}))
'@
    try {
        [IO.File]::WriteAllText($GdlRuntimeHelper, $GdlRuntimeCode, [Text.UTF8Encoding]::new($false))
        $GdlRuntimeJson = Invoke-Checked $Python @($GdlRuntimeHelper,$Image,$RuntimeToolchain) 'Runtime DLL packaging failed'
        $GdlRuntimeResult = ($GdlRuntimeJson -join [Environment]::NewLine) | ConvertFrom-Json
        Write-Host ('Verified runtime files beside native executable: ' + (($GdlRuntimeResult.files | ForEach-Object { $_.name }) -join ', '))
        return $GdlRuntimeResult
    }
    finally {
        Remove-Item -LiteralPath $GdlRuntimeHelperDirectory -Recurse -Force -ErrorAction SilentlyContinue
    }
}

if (-not $Toolchain) {
    foreach ($CandidateCache in @((Join-Path $RecompilerBuild 'CMakeCache.txt'), (Join-Path $DefaultBuildRoot 'n64recomp\CMakeCache.txt'))) {
        $Recorded = Read-CacheValue $CandidateCache 'CMAKE_CXX_COMPILER'
        if ($Recorded -and (Test-Path -LiteralPath $Recorded)) { $Toolchain = Split-Path -Parent $Recorded; break }
    }
    if (-not $Toolchain) {
        $AvailableClang = Get-Command clang++.exe -ErrorAction SilentlyContinue
        if ($AvailableClang) { $Toolchain = Split-Path -Parent $AvailableClang.Source }
    }
}
if (-not $Toolchain) { throw 'Set -Toolchain or GDL_CLANG_BIN to the directory containing clang.exe and clang++.exe.' }
$Toolchain = [IO.Path]::GetFullPath($Toolchain)
$GdlClang = Join-Path $Toolchain 'clang.exe'
$GdlClangXX = Join-Path $Toolchain 'clang++.exe'
foreach ($Executable in @($GdlClang,$GdlClangXX)) {
    if (-not (Test-Path -LiteralPath $Executable -PathType Leaf)) { throw "Required compiler missing: $Executable" }
}
$GdlCMake = Resolve-Tool 'cmake.exe' @((Join-Path $Toolchain 'cmake.exe'))
$GdlNinja = Resolve-Tool 'ninja.exe' @((Join-Path $Toolchain 'ninja.exe'))
$GdlGit = Resolve-Tool 'git.exe' @()
$GdlPython = Resolve-Tool 'python.exe' @()
Invoke-Checked $GdlPython @('-c','import sys; sys.exit(sys.version_info < (3,11))') 'A working Python 3.11+ interpreter is required'
$GdlCTest = ''
if (-not $SkipTests -and -not $RecompilerOnly) {
    if ($CTest) {
        if (-not (Test-Path -LiteralPath $CTest -PathType Leaf)) { throw "Explicit CTest path does not exist: $CTest" }
        $GdlCTest = [IO.Path]::GetFullPath($CTest)
    } else {
        $GdlCTest = Resolve-Tool 'ctest.exe' @((Join-Path $Toolchain 'ctest.exe'), (Join-Path (Split-Path -Parent $GdlCMake) 'ctest.exe'))
    }
}
Write-Host "Compiler: $GdlClangXX"
Write-Host "CMake: $GdlCMake"
Write-Host "Ninja: $GdlNinja"
Write-Host "Python: $GdlPython"
Write-Host $(if ($SkipTests -or $RecompilerOnly) { 'CTest: not requested for this invocation' } else { "CTest: $GdlCTest" })
Write-Host "Build root: $BuildRoot"

# Use the reviewed vendor revisions and existing local patch. Never fetch,
# checkout, reset, or reapply a patch over the user's working tree.
$N64Head = (& $GdlGit -C $Vendor rev-parse HEAD | Out-String).Trim()
if ($LASTEXITCODE -ne 0 -or $N64Head -ne '598ce2080004a5672d604dceadbda436045307b7') { throw 'N64Recomp vendor HEAD does not match the reviewed base revision.' }
Invoke-Checked $GdlGit @('-C',$Vendor,'apply','--reverse','--check',$Patch) 'The reviewed Vegas patch is not applied exactly; reconcile source and patch before building'
$Submodules = (& $GdlGit -C $Vendor submodule status --recursive | Out-String)
if ($LASTEXITCODE -ne 0 -or $Submodules -match '(?m)^[-+U]') { throw 'N64Recomp submodules are missing or differ from their pinned revisions. Initialize the reviewed submodules first.' }
$SdlHead = ''
if (-not $Headless) {
    $SdlHead = (& $GdlGit -C $SdlVendor rev-parse HEAD | Out-String).Trim()
    if ($LASTEXITCODE -ne 0 -or $SdlHead -ne 'a8589a84226a6202831a3d49ff4edda4acab9acd') { throw 'SDL vendor HEAD must be the reviewed release-3.2.24 revision.' }
    Invoke-Checked $GdlGit @('-C',$SdlVendor,'diff','--quiet','HEAD','--') 'SDL vendor tracked sources differ from the reviewed release'
}
Check-Cache $RecompilerBuild $Vendor $GdlClangXX
Check-Cache $NativeBuild $GdlRoot $GdlClangXX
New-Item -ItemType Directory -Force -Path $BuildRoot | Out-Null
$Generated = Join-Path $GdlRoot 'recomp\generated'
if ($BuildRoot.TrimEnd('\','/') -ine ([IO.Path]::GetFullPath($DefaultBuildRoot)).TrimEnd('\','/')) {
    $Generated = Join-Path $BuildRoot 'recomp_generated'
}
$Config = Join-Path $BuildRoot 'gdl_build.toml'
Invoke-Checked $GdlPython @((Join-Path $GdlRoot 'tools\prepare_build_config.py'),'--config',(Join-Path $GdlRoot 'recomp\config\gdl.toml'),'--output',$Config,'--generated-dir',$Generated) 'Could not prepare isolated translator configuration'
$CommonCMake = @('-G','Ninja','-DCMAKE_BUILD_TYPE=Release',"-DCMAKE_C_COMPILER=$GdlClang","-DCMAKE_CXX_COMPILER=$GdlClangXX","-DCMAKE_MAKE_PROGRAM=$GdlNinja")
# Reuse objects compiled before, in any build folder.
$GdlCcache = Join-Path (Split-Path -Parent $GdlClang) 'ccache.exe'
if (Test-Path -LiteralPath $GdlCcache) { $CommonCMake += "-DCMAKE_C_COMPILER_LAUNCHER=$GdlCcache","-DCMAKE_CXX_COMPILER_LAUNCHER=$GdlCcache" }
Invoke-Checked $GdlCMake (@('-S',$Vendor,'-B',$RecompilerBuild)+$CommonCMake) 'Recompiler configuration failed'
Invoke-Checked $GdlCMake @('--build',$RecompilerBuild,'--target','N64RecompCLI','--parallel',"$Jobs") 'Recompiler build failed'
Invoke-Checked (Join-Path $RecompilerBuild 'N64Recomp.exe') @($Config) 'Guest translation failed; inspect the selected generated directory/recomp_report.json'
if ($RecompilerOnly) { Write-Host "Translator and generated code ready: $RecompilerBuild; $Generated"; return }
$SdlSetting = if ($Headless) { 'OFF' } else { 'ON' }
# Explicit opt-in on clean builds; omitted preserves an existing reviewed cache.
$GdlLtoCMake = if ($ThinLto) { @('-DGDL_ENABLE_THINLTO=ON') } else { @() }
Invoke-Checked $GdlCMake (@('-S',$GdlRoot,'-B',$NativeBuild)+$CommonCMake+$GdlLtoCMake+@("-DPython3_EXECUTABLE=$GdlPython","-DGDL_ENABLE_SDL=$SdlSetting",'-DGDL_BUILD_GAME=ON','-DGDL_BUILD_TESTS=ON',"-DGDL_GENERATED_DIR=$Generated","-DGDL_RECOMPILER_BUILD_DIR=$RecompilerBuild")) 'Native host configuration failed'
Invoke-Checked $GdlCMake @('--build',$NativeBuild,'--parallel',"$Jobs") 'Native host build failed'
$GdlRuntimePackage = Install-GdlRuntimeDlls (Join-Path $NativeBuild 'gdl_port.exe') $Toolchain $GdlPython
if (-not $SkipTests) { Invoke-Checked $GdlCTest @('--test-dir',$NativeBuild,'--output-on-failure') 'A required native regression test failed' }
$Manifest = [ordered]@{
    schema='GDL_BUILD_V1'; completed_utc=[DateTime]::UtcNow.ToString('o'); build_root=$BuildRoot;
    compiler=$GdlClangXX; cmake=$GdlCMake; ninja=$GdlNinja; python=$GdlPython; ctest=$GdlCTest;
    n64recomp_base=$N64Head; vegas_patch_sha256=(Get-FileHash -LiteralPath $Patch -Algorithm SHA256).Hash.ToLowerInvariant();
    sdl_revision=$SdlHead; headless=[bool]$Headless; tests_run=(-not $SkipTests);
    thinlto=((Read-CacheValue (Join-Path $NativeBuild 'CMakeCache.txt') 'GDL_ENABLE_THINLTO') -eq 'ON');
    generated_directory=$Generated; recompiler_build=$RecompilerBuild; native_build=$NativeBuild;
    runtime_dll_manifest=$GdlRuntimePackage.manifest_path; runtime_dll_manifest_sha256=$GdlRuntimePackage.manifest_sha256;
    runtime_dlls=@($GdlRuntimePackage.files | Where-Object { $_.kind -eq 'runtime_dll' });
    runtime_licenses=@($GdlRuntimePackage.files | Where-Object { $_.kind -eq 'runtime_license' })
}
$Manifest | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $BuildRoot 'build_manifest.json') -Encoding UTF8
Write-Host "Built: $(Join-Path $NativeBuild 'gdl_port.exe')"
