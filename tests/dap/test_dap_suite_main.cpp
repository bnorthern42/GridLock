#include <QCoreApplication>

int run_dap_parser(int argc, char** argv);
int run_dap_variables(int argc, char** argv);
int run_dap_lifecycle(int argc, char** argv);
int run_dap_native_bridge(int argc, char** argv);

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  int status = 0;
  status |= run_dap_parser(argc, argv);
  status |= run_dap_variables(argc, argv);
  status |= run_dap_lifecycle(argc, argv);
  status |= run_dap_native_bridge(argc, argv);
  return status;
}
