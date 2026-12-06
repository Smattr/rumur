/// @file
/// @brief Functionality related to locating things based our install location

#pragma once

#include <iostream>

/// print install prefix
///
/// @param out Stream to print install prefix to
/// @return 0 on success
int print_install_prefix(std::ostream &out);

/// print RC setup script
///
/// @param out Stream to print script to
/// @return 0 on success
int print_rc(std::ostream &out);
