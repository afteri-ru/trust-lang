#include "utils/utils.hpp"

#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace trust {

// Канал вывода процесса (не факт компилятора): приёмник stdout/stderr, подменяемый на время
// (тесты/встраивание) через RAII-пару setOuts/setErrs. [pipeline.process-owner] запрещает мутабельные процессные
// ГЛОБАЛЫ-ФАКТЫ; здесь хранится окружение вывода, а не состояние компиляции.
static std::ostream* s_out = &std::cout;
static std::ostream* s_err = &std::cerr;

std::ostream& outs() {
    return *s_out;
}

std::ostream& errs() {
    return *s_err;
}

std::ostream* setOuts(std::ostream* os) {
    auto prev = s_out;
    s_out = os ? os : &std::cout;
    return prev;
}

std::ostream* setErrs(std::ostream* os) {
    auto prev = s_err;
    s_err = os ? os : &std::cerr;
    return prev;
}

std::string readFile(std::string const& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("trust::readFile: cannot open file: " + path);
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

std::string readLine(std::istream& in) {
    std::string line;
    if (!std::getline(in, line)) {
        throw std::runtime_error("trust::readLine: stream read failed (EOF or error)");
    }
    return line;
}

std::string readAll(std::istream& in) {
    std::ostringstream buffer;
    buffer << in.rdbuf();
    if (in.bad()) {
        throw std::runtime_error("trust::readAll: stream read failed");
    }
    return buffer.str();
}

void writeStream(std::ostream& out, std::string const& data) {
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!out) {
        throw std::runtime_error("trust::writeStream: stream write failed");
    }
}

} // namespace trust