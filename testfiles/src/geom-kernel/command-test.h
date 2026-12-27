// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef PROOF_GK_COMMAND_TEST
#define PROOF_GK_COMMAND_TEST
#include "geom-kernel/api.h"
namespace GKTest {
uint64_t commands(std::string const &,Proof::GK::InputSet const &,bool expect=true);
void timing(std::string const &,Proof::GK::InputSet);
}
#endif
