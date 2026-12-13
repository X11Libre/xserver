srcs_xorg_loader = [
    'loader.c',
    'loadmod.c',
]

xf86_proc_vector_debug_args = []
if get_option('xf86-proc-vector-debug')
    xf86_proc_vector_debug_args += '-DXF86_PROC_VECTOR_DEBUG'
endif

xorg_loader = static_library('xorg_loader',
    srcs_xorg_loader,
    include_directories: [inc, xorg_inc],
    dependencies: [common_dep, dl_dep],
    c_args: [xorg_c_args, xf86_proc_vector_debug_args],
)

xorg_symbol_test = executable('xorg_symbol_test',
    'symbol-test.c',
    dependencies: dl_dep,
)
