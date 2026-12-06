#include <QApplication>

int run_execution_control_dock(int argc, char** argv);
int run_event_point_dialog(int argc, char** argv);
int run_event_point_actions_ui(int argc, char** argv);
int run_timepoints(int argc, char** argv);
int run_execution_control_integration(int argc, char** argv);

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  int status = 0;
  status |= run_execution_control_dock(argc, argv);
  status |= run_event_point_dialog(argc, argv);
  status |= run_event_point_actions_ui(argc, argv);
  status |= run_timepoints(argc, argv);
  status |= run_execution_control_integration(argc, argv);
  return status;
}
