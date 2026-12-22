#include "test_framework.h"

#include "logger/logger.h"
#include "test_helpers.h"

#include <cstring>
#include <iostream>

int main(int argc, char** argv)
{
    const char* filter = argc > 1 ? argv[1] : nullptr;

    InitializeTestEnvironment();
    Log_Init();

    int run = 0;
    int failed = 0;
    for (const egtest::TestCase& test : egtest::Registry()) {
        if (filter != nullptr && std::strstr(test.name, filter) == nullptr) {
            continue;
        }
        egtest::CurrentTestFailures() = 0;
        std::cout << "[ RUN      ] " << test.name << "\n";
        test.func();
        ++run;
        if (egtest::CurrentTestFailures() == 0) {
            std::cout << "[       OK ] " << test.name << "\n";
        } else {
            std::cout << "[  FAILED  ] " << test.name << "\n";
            ++failed;
        }
    }

    Log_Shutdown();
    CleanupTestEnvironment();

    std::cout << "\n==== " << (run - failed) << "/" << run << " test cases passed ====\n";
    return failed == 0 ? 0 : 1;
}
