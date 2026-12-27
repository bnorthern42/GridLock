# Reference v2.0 Example Plugins (`plugins/examples/`)
# Pure-C99 shared modules built strictly against `include/gridlock/plugin_api.h` (zero Qt/C++ headers).

examples_inc = include_directories('../../include')

example_sparse_matrix_viz = shared_module('sparse_matrix_viz',
  ['sparse_matrix_viz/sparse_matrix_viz.c'],
  include_directories : examples_inc,
  c_args : ['-std=c99', '-Wall', '-Wextra', '-Wpedantic', '-Werror'],
  build_by_default : true,
  install : false,
)

example_lang_pack_template = shared_module('lang_pack_template',
  ['lang_pack_template/lang_pack_template.c'],
  include_directories : examples_inc,
  c_args : ['-std=c99', '-Wall', '-Wextra', '-Wpedantic', '-Werror'],
  build_by_default : true,
  install : false,
)
