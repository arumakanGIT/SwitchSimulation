#include "Logger.hpp"

void init_Logger() {
  auto &logger = logging::Logger::instance();
  logger.init(logging::LogLevel::DEBUG);

  logger.addSink(std::make_unique<logging::ConsoleSink>());

  logging::LogFormat default_format("(%file%::%line%) >> %msg%");

  logger.setDefaultFormat(default_format);
}

int main(int argc, char *argv[]) {
  init_Logger();

  LOG_PRINT("Hello, World!");

  return 0;
}