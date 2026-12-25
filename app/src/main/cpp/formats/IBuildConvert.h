#pragma once

#include "Bdx.h"
#include "IBuild.h"
#include "Litematic.h"
#include "Schematic.h"

namespace infinite::formats {

Schematic schematicFromIBuild(const IBuild& document);
Litematic litematicFromIBuild(const IBuild& document);
Bdx bdxFromIBuild(const IBuild& document);

}
