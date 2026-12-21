# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Enrico Weigelt, metux IT consult <info@metux.net>

null_link_with = []
if host_machine.system() in ['cygwin', 'windows']
    null_link_with += xserver_exec
endif

null_module = shared_module(
    'null_drv',
    'null.c',
    name_prefix: '',
    include_directories: [inc, xorg_inc],
    c_args: xorg_c_args,
    dependencies: [common_dep],
    link_with: null_link_with,
    install: true,
    install_dir: join_paths(module_abi_dir, 'drivers'),
)

xorg_build_root = join_paths(meson.project_build_root(), 'hw', 'xfree86')
symbol_test_args = [
    join_paths(xorg_build_root, 'libxorgserver.so'),
    join_paths(xorg_build_root, 'dixmods', 'libshadow.so'),
    join_paths(xorg_build_root, 'drivers', 'video', 'null', 'null_drv.so'),
]

test('null symbol test',
    xorg_symbol_test,
    args: symbol_test_args,
)
