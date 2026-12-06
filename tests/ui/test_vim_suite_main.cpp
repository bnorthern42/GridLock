#include <QApplication>

int run_vim_motions(int argc, char** argv);
int run_vim_operators_textobjects(int argc, char** argv);
int run_vim_repeat_macros_ex(int argc, char** argv);

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  int status = 0;
  status |= run_vim_motions(argc, argv);
  status |= run_vim_operators_textobjects(argc, argv);
  status |= run_vim_repeat_macros_ex(argc, argv);
  return status;
}
