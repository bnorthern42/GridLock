#include <QApplication>

int run_editor_viewport(int argc, char** argv);
int run_editor_controller(int argc, char** argv);
int run_editor_gutter(int argc, char** argv);
int run_box_selection_and_batch_edits(int argc, char** argv);
int run_anchor_virt_lines(int argc, char** argv);

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  int status = 0;
  status |= run_editor_viewport(argc, argv);
  status |= run_editor_controller(argc, argv);
  status |= run_editor_gutter(argc, argv);
  status |= run_box_selection_and_batch_edits(argc, argv);
  status |= run_anchor_virt_lines(argc, argv);
  return status;
}
