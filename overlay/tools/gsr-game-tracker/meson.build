if host_machine.system() == 'windows'
    c_compiler = meson.get_compiler('c')
    executable(
        'sgsr-game-tracker',
        [
            'native_games.c',
            'game_name.c',
            'main.c',
        ],
        c_args : ['-D_CRT_SECURE_NO_WARNINGS'],
        dependencies : [c_compiler.find_library('user32', required : true)],
        install : true,
    )
endif
