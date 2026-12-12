srcs_iris = [
    'iris.c',
    'iris_generation_registry.c',
    'iris_lease_state.c',
    'iris_color.c',
]

iris_deps = common_dep
if m_dep.found()
    iris_deps += [m_dep]
endif

libxserver_iris = static_library('xserver_iris',
    srcs_iris,
    include_directories: inc,
    dependencies: iris_deps,
)
