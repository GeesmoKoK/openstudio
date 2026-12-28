// PipeWire (through its JACK interface) and JACK. The library is looked for while running, so that no package depends on it.
#pragma once
#include <string>
#include <utility>
#include <vector>

namespace tram::jack {
bool available();                 // there is a library and a server that answers
bool missing();                   // PipeWire runs, but its JACK library is not installed
bool pipewire();                  // the server is PipeWire
struct Target { std::string name; std::vector<std::string> ports; };
std::vector<Target> targets();    // what can be listened to: sound cards first, then other programs
int outputs();                    // our own, while the driver runs; else 0
std::vector<std::pair<int, std::string>> links();       // {output from 0, port}
bool link(int output, const std::string& port, bool on);
}  // namespace tram::jack
