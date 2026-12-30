"""Builds Metal Slug, 2, 2 Turbo and X, each one program.

    games12/build.py [1] [2] [2t] [x]      (all four, if none is named)

The programs go into ../../slug-private/out. The translated games and the ready-made objects have to be in slug-private.
Where the games differ in a shared file, it has #if SLUG_GAME == SLUG_MS1 / SLUG_MS2 / SLUG_MS2T / SLUG_MSX.
The order of the flags and of the things to link matters: the finished programs are compared with
slug-private/expected.txt, byte for byte.
"""
import sys
from collections import namedtuple
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / 'tools'))
import slugbuild

Game = namedtuple('Game', 'program folder number board')
GAMES = {
    '1': Game('mslug', 'ms1', 'SLUG_MS1', 'toolkit1'),
    '2': Game('mslug2', 'ms2', 'SLUG_MS2', 'toolkit2'),
    '2t': Game('mslug2t', 'ms2', 'SLUG_MS2T', 'toolkit2'),
    'x': Game('mslugx', 'msx', 'SLUG_MSX', 'toolkit2'),
}
NUMBERS = ['-DSLUG_MS1=1', '-DSLUG_MS2=2', '-DSLUG_MS2T=3', '-DSLUG_MSX=4']

LIB = slugbuild.S / 'lib'
SHARED = slugbuild.S / 'shared'
NEOGECOMP = LIB / 'neogecomp'
OBJECTS = slugbuild.OBJECTS
EXPECTED = slugbuild.P / 'expected.txt'
LINUX = slugbuild.LINUX
MAC = slugbuild.MAC  # (tools/mac.py)
SDL = slugbuild.SDL2 / 'include/SDL2'


def include(*folders):
    """-I for each folder"""
    return ['-I' + str(folder) for folder in folders]


def toolkit(folder):
    """The folders of the arcade board's source"""
    return [
        *include(folder / 'include', folder / 'src', folder / 'ext/stb', folder / 'ext/font8x8', folder / 'ext/musashi',
                 str(folder) + '-gen', folder / 'ext/z80'),
        '-isystem', folder / 'ext/ymfm/src', '-isystem', SDL,
    ]


# The arcade board: 1 has an older one than 2, 2 Turbo and X
TOOLKITS = {name: toolkit(LIB / name) for name in ('toolkit1', 'toolkit2')}
TOOLKIT2 = LIB / 'toolkit2'

MUSASHI = '-DMUSASHI_CNF="ng_musashi_conf.h"'
OPTIMIZE = ['-O2', '-DNDEBUG']
CPP20 = ['-std=c++20', *OPTIMIZE]
QUIET = ['-w', *CPP20]
TRAINING = include(SHARED / 'training')
# Menu and shaders
LOOK = include(
    SHARED, SHARED / 'shaders/shading', SHARED / 'look/recomp-common', SHARED / 'shaders', SHARED / 'shaders/common',
    SHARED / 'shaders/common/sdl2more', NEOGECOMP / 'recomp-common', NEOGECOMP / 'port', NEOGECOMP / 'runtime', SDL)

WINDOWS_LIBRARIES = [
    '-mwindows', '-lkernel32', '-luser32', '-lgdi32', '-lwinspool', '-lshell32', '-lole32', '-loleaut32', '-luuid',
    '-lcomdlg32', '-ladvapi32',
]
# Saves are read and written through functions of our own
WRAP_FILES = '-Wl,--wrap=fwrite,--wrap=fread,--wrap=fseek'


def build_board(build, key):
    """The board, the player's window and the game's own code, in the order they are linked in"""
    game = GAMES[key]
    objects = OBJECTS / key
    board = OBJECTS / game.board
    flags = [
        '-std=gnu11', *OPTIMIZE, '-DNG_HAVE_SDL', MUSASHI, *NUMBERS, '-DSLUG_GAME=' + game.number, *TRAINING,
    ]
    translated_code = ['-DMSLUG_HAVE_RECOMP'] if key == '1' else []

    def compile_c(name, *steps, more=()):
        return build.cc(f'games12/{name}.c', [*flags, *more, *TOOLKITS[game.board]], steps=steps)

    sound = build.cc('games12/ym2610.cpp', ['-std=gnu++14', *OPTIMIZE, *TOOLKITS['toolkit2']])
    folder = compile_c('dir')
    lspc = compile_c('lspc', 'gather')
    fps60 = compile_c('60/fps60', more=['-DSLUG_SWITCH60'])
    window = compile_c('window', more=include(SHARED / 'shaders'))
    board_main = compile_c('ng')
    video = compile_c(game.folder + '/video', 'own', more=translated_code)
    soft_edges = build.cc('games12/soft_edges.cpp', [*CPP20])
    execute = compile_c(game.folder + '/exec', 'gather', more=translated_code)
    main_object = board / 'main.c.obj'
    translated = [objects / f'recomp_{part:02}.obj' for part in range(16)]
    table = objects / 'recomp_table.obj'

    if key == '1':
        controls = compile_c('io', 'gather')
        own = compile_c('ms1/ms1game', 'gather', more=translated_code)
        return [
            sound, main_object, table, *translated, folder, lspc, controls, window, board_main, video, soft_edges, fps60, execute,
            own,
        ]
    if key == 'x':
        bus = build.step(objects / 'bus.o', 'gather')
        native = build.step(objects / 'native.o', 'gather')
        return [
            *([] if MAC else ['-Wl,--wrap=io_read8']), sound, execute, board_main, video, soft_edges, lspc, fps60, window, folder, bus, native,
            objects / 'm68kops.o', *translated, table,
        ]
    controls = compile_c('io', 'gather')
    return [
        sound, main_object, folder, lspc, fps60, controls, window, board_main, video, soft_edges, *translated, table,
        objects / 'game.o', execute,
    ]


def board_libraries(build, key):
    """The ready-made libraries of the board"""
    board = OBJECTS / GAMES[key].board
    arcade = 'libarcade1.a' if key == '1' else 'libneogeorecomp.a'
    return [
        build.step(board / arcade, 'gather-lib'),
        *([] if MAC else ['-ldbghelp']),
        build.step(board / 'libmusashi.a', 'gather-lib'),
        '-lm',
        board / 'libz80core.a',
        board / 'libymfm.a',
        *([] if LINUX else [slugbuild.SDL2 / 'lib/libSDL2-2.0.0.dylib', '-lz'] if MAC else [slugbuild.SDL2 / 'lib/libSDL2.dll.a']),
    ]


def build_practice(build, key):
    """Practice, Score attack and the Vulcan Fix"""
    folders = [
        *include(SHARED / 'training', NEOGECOMP / 'runtime', NEOGECOMP / 'port', SHARED / 'training/look/recomp-common',
                 NEOGECOMP / 'recomp-common'),
        *TOOLKITS['toolkit2'],
        *include(SHARED / 'training/nc', NEOGECOMP / 'machine'),
    ]
    tools = [f'shared/training/slug_{name}.cpp' for name in ('training', 'nc', 'vulcan', 'attack')]
    objects = []
    for source in (*tools, 'lib/neogecomp/recomp-common/settings.cpp'):
        objects.append(build.cc(source, [*CPP20, MUSASHI, *folders]))
    for source in ('games12/runngun.cpp', f'games12/{GAMES[key].folder}/game.cpp'):
        objects.append(build.cc(source, [*CPP20, *include(SHARED / 'training/nc/runtime'), *folders]))
    return objects


def build_extras(build):
    """Menu, shaders, screenshots and videos, less input lag"""
    menu = [
        '-std=gnu++20', *OPTIMIZE,
        *include(NEOGECOMP / 'recomp-common', SHARED / 'look/recomp-common', SHARED / 'training'), *LOOK,
    ]
    buttons = [
        '-w', '-std=gnu++20', *OPTIMIZE,
        *include(slugbuild.SDL3 / 'include', SHARED / 'look/recomp-common', NEOGECOMP / 'recomp-common'),
    ]
    board = include(TOOLKIT2 / 'include', TOOLKIT2 / 'src')
    capture = include(SHARED / 'training', SHARED / 'training/look/recomp-common', NEOGECOMP / 'third_party',
                      LIB / 'faac/include', TOOLKIT2 / 'include')
    objects = [
        build.cc('shared/look/recomp-common/menu.cpp', menu),
        build.cc('games12/slug_menu.cpp', menu),
        build.cc('shared/slug_buttons.cpp', buttons),
    ]
    for name in ('slug_shade', 'shading/shading', 'common/slug_border', 'common/slug_hdr_vk'):
        objects.append(build.cc(f'shared/shaders/{name}.cpp', [*QUIET, '-DSDL_MAIN_HANDLED', *LOOK]))
    objects.append(build.cc('shared/slug_qol12.cpp', [*QUIET, *LOOK, *board]))
    for name in ('slug_capture', 'slug_capture12'):
        objects.append(build.cc(f'shared/{name}.cpp', [*QUIET, *LOOK, *capture]))
    objects.append(OBJECTS / 'neogecomp/libvideo_encoders.a')
    objects.append(build.cc('shared/slug_lag12.cpp', [*QUIET, *LOOK, *TRAINING, *board]))
    return objects


def build_game(key):
    """One program. True: as expected"""
    build = slugbuild.Build(GAMES[key].program, slugbuild.OUT)
    if MAC:
        # What --wrap does elsewhere is done to each object here
        build.wraps = ('fwrite', 'fread', 'fseek', *(['io_read8'] if key == 'x' else []))
    board = build_board(build, key)
    libraries = board_libraries(build, key)
    practice = build_practice(build, key)
    extras = build_extras(build)
    if MAC:
        return build.link([*board, *practice, *extras, *libraries])
    # The marks before and behind the gathered variables
    low = build.cc('shared/slug_keep_lo.c', ['-O2'], steps=['gather-lo'])
    high = build.cc('shared/slug_keep_hi.c', ['-O2'], steps=['gather-hi'])
    if LINUX:
        # What lies under SDL's window, for Vulkan
        window_system = build.cc('shared/shaders/common/slug_wm_linux.c', ['-O2', *include(SDL)])
        libraries = [library for library in libraries if library not in ('-ldbghelp', '-lm')]
        # SDL2 is the "classic" one of the SDK. It goes beside the programs.
        return build.link([
            low, *board, *practice, *extras, window_system, '-Wl,--start-group', *libraries, '-Wl,--end-group',
            WRAP_FILES, slugbuild.X.CLASSIC, '-lz', '-lpthread', '-ldl', '-lm', high,
        ])
    return build.link(
        [*board, *libraries, *WINDOWS_LIBRARIES, *practice, WRAP_FILES, *extras, low, high, build.utf8(),
         '-mwindows'], EXPECTED)


def main():
    keys = [name.lower() for name in sys.argv[1:]] or list(GAMES)
    unknown = [key for key in keys if key not in GAMES]
    if unknown:
        sys.exit(f'which game? {unknown}; {list(GAMES)}')
    sys.exit(not all([build_game(key) for key in keys]))


if __name__ == '__main__':
    main()
