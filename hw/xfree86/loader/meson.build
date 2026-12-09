# Xaverius loader symbol test - only on platforms with dlopen support
if has_dl
    xorg_symbol_test = executable('xorg_symbol_test',
        'symbol-test.c',
        dependencies: dl_dep,
    )
endif
