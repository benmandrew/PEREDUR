#pragma once

// The breach tool's entry point, with a name of its own so that
// tools/spot-forkserver can link it beside Spot's tools.
extern "C" int breach_main(int argc, char** argv);
