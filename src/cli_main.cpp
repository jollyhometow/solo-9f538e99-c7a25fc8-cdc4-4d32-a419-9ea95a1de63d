// cli_main.cpp — command-line solver / trial runner / health probe.
//
//   membrane-cli                 read one request JSON from stdin
//   membrane-cli solve [FILE]    read request from FILE (default: stdin)
//   membrane-cli trial [FILE]    run the raise-one-unload-other dataset
//   membrane-cli --healthcheck URL
//   membrane-cli --version
#include "http_server.hpp"
#include "trial_runner.hpp"
#include "membrane/json_api.hpp"
#include "membrane/contact_solver.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

std::string readAll(std::istream& in) {
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

int runSolve(const std::string& file) {
    std::string text;
    if (file.empty() || file == "-") {
        text = readAll(std::cin);
    } else {
        std::ifstream f(file, std::ios::binary);
        if (!f) {
            std::cerr << "cannot open request file: " << file << "\n";
            return 2;
        }
        text = readAll(f);
    }
    membrane::JsonResponse resp = membrane::solveJson(text);
    std::cout << resp.body << "\n";
    return resp.http_status == 200 ? 0 : 1;
}

int runTrial(const std::string& file) {
    membrane::TrialReport rep;
    if (file.empty())
        rep = membrane::runTrialFile(membrane::locateTrialFile());
    else
        rep = membrane::runTrialFile(file);
    std::cout << rep.body << "\n";
    if (rep.http_status != 200) return 2;
    return rep.all_checks_passed ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 2) {
        std::string a = argv[1];
        if (a == "--version" || a == "-v") {
            std::cout << membrane::version() << "\n";
            return 0;
        }
        if (a == "--healthcheck") {
            if (argc < 3) {
                std::cerr << "usage: membrane-cli --healthcheck URL\n";
                return 2;
            }
            return membrane::http::healthCheck(argv[2]) ? 0 : 1;
        }
        if (a == "trial") {
            std::string file = argc >= 3 ? argv[2] : std::string();
            return runTrial(file);
        }
        if (a == "solve") {
            std::string file = argc >= 3 ? argv[2] : std::string();
            return runSolve(file);
        }
        if (a == "--help" || a == "-h") {
            std::cout
                << "usage:\n"
                << "  membrane-cli [solve] [request.json]  (stdin if no file)\n"
                << "  membrane-cli trial [trial.json]\n"
                << "  membrane-cli --healthcheck http://host:port/healthz\n"
                << "  membrane-cli --version\n";
            return 0;
        }
        // Otherwise treat argv[1] as a request file path.
        return runSolve(a);
    }
    return runSolve(std::string());
}
