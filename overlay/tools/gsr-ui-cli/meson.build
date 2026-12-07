if host_machine.system() == 'windows'
    c_compiler = meson.get_compiler('c')
    executable(
        'sgsr-ui-cli',
        ['main.c'],
        c_args : ['-D_CRT_SECURE_NO_WARNINGS'],
        dependencies : [c_compiler.find_library('ws2_32', required : true)],
        install : true,
    )
endif
