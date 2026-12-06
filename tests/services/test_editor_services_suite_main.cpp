#include <QApplication>

int run_treesitter_service(int argc, char** argv);
int run_ast_outline_and_selection(int argc, char** argv);
int run_sticky_scope_headers(int argc, char** argv);
int run_inline_rank_lens(int argc, char** argv);
int run_large_file_performance(int argc, char** argv);

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  int status = 0;
  status |= run_treesitter_service(argc, argv);
  status |= run_ast_outline_and_selection(argc, argv);
  status |= run_sticky_scope_headers(argc, argv);
  status |= run_inline_rank_lens(argc, argv);
  status |= run_large_file_performance(argc, argv);
  return status;
}
