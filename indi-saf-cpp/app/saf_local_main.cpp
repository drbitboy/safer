// saf_local_main.cpp -- the standalone program. All the work is in
// saf_local.cpp (safer_init / safer_pass / safer_shutdown), which is also
// linked, without this file, into the MagAOX app (../magaox/).
#include "saf_local.hpp"

int main(int argc, char** argv) {
    saf::Config cfg;
    saf::safer_init(argc, argv, cfg);
    while (!saf::safer_done()) {
        saf::safer_pass(cfg);
    }
    return saf::safer_shutdown();
}
