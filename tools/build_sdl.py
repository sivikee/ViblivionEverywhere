# Builds SDL2 as a static library into build/sdl2, for a release build of the launcher (cmake -DVE_STATIC_SDL=ON):
# the binary then needs no SDL2 installed. On Linux SDL2 loads X11, Wayland and the audio backends at run time, so
# their development headers are needed here (see .github/workflows/release.yml) but nothing extra on players' PCs.
# Windows: Visual Studio's compiler, with the C runtime built in. Needs deps/sdl from tools/get_deps.py --sdl.
#
#   python3 -I tools/build_sdl.py
import os, shutil, subprocess, sys, tarfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VER = '2.30.12'
OUT = os.path.join(ROOT, 'build', 'sdl2')
WORK = os.path.join(ROOT, 'build', 'sdl2-src')


def run(*cmd):
    print('+', ' '.join(cmd), flush=True)
    subprocess.run(cmd, check=True)


def main():
    for d in (WORK, OUT):
        shutil.rmtree(d, ignore_errors=True)
    os.makedirs(WORK)
    with tarfile.open(os.path.join(ROOT, 'deps', 'sdl', f'SDL2-{VER}.tar.gz')) as t:
        # Without its links (only its Android sample project has any), which the safe filter would refuse anyway.
        files = [m for m in t.getmembers() if not (m.issym() or m.islnk())]
        if hasattr(tarfile, 'data_filter'):
            t.extractall(WORK, members=files, filter='data')
        else:
            t.extractall(WORK, members=files)
    src, build = os.path.join(WORK, f'SDL2-{VER}'), os.path.join(WORK, 'build')
    args = ['-DSDL_SHARED=OFF', '-DSDL_STATIC=ON', '-DSDL_TEST=OFF', f'-DCMAKE_INSTALL_PREFIX={OUT}']
    if sys.platform == 'win32':
        args += ['-G', 'Visual Studio 17 2022', '-A', 'x64', '-DSDL_FORCE_STATIC_VCRT=ON',
                 '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded']
    else:
        args += ['-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_POSITION_INDEPENDENT_CODE=ON']
        if sys.platform == 'darwin':
            args += ['-DCMAKE_OSX_DEPLOYMENT_TARGET=13.3', '-DCMAKE_OSX_ARCHITECTURES=arm64']
    run('cmake', '-S', src, '-B', build, *args)
    run('cmake', '--build', build, '--config', 'Release', '--target', 'install')
    shutil.copyfile(os.path.join(src, 'LICENSE.txt'), os.path.join(OUT, 'LICENSE.txt'))
    print('==>', OUT)


if __name__ == '__main__':
    main()
