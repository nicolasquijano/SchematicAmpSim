#pragma once
// The block folders compiled into the binary. Data only: this library does not depend on the engine.

#include <map>
#include <string>

namespace sas {

// "<kind>/<id>" (later versions "<kind>/<id>@<n>") -> (file name -> content). Generated at configure time from blocks/<kind>/<id>[@n]/.
const std::map<std::string, std::map<std::string, std::string>>& embeddedBlockFiles();

}  // namespace sas
