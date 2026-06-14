#include <cstdio>
#include <cstring>
#include <string>

#include "action/os_driver.hpp"
#include "action/router.hpp"

int main(int argc, char** argv) {
    // Usage: pilot_act [--dry] <command words...>
    //   --dry : route and print the action without executing it.
    bool dry = false;
    int i = 1;
    if (argc > 1 && std::strcmp(argv[1], "--dry") == 0) {
        dry = true;
        i = 2;
    }
    if (i >= argc) {
        std::printf("Usage: pilot_act [--dry] <command>\n");
        return 2;
    }

    std::string text;
    for (; i < argc; ++i) {
        if (!text.empty()) text += ' ';
        text += argv[i];
    }

    pilot::action::Router router;
    pilot::action::Action a = router.route(text);
    std::printf("input : \"%s\"\n", text.c_str());
    std::printf("action: %s%s%s\n", pilot::action::to_string(a.kind),
                a.arg.empty() ? "" : " -> ", a.arg.c_str());

    if (a.kind == pilot::action::ActionKind::None) {
        std::printf("(no match)\n");
        return 1;
    }
    if (dry) return 0;

    pilot::action::OsDriver driver;
    const bool ok = driver.execute(a);
    std::printf("executed: %s\n", ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}
