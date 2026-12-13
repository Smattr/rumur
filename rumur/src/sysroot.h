/// @file
/// @brief Functionality related to locating things based our install location

#pragma once

#include <iostream>

/// print flags to pass to the C++ compiler when using librumur
///
/// @param out Stream to print library path to
/// @return 0 on success
int print_cxxflags(std::ostream &out);

/// print the absolute path of a library installed with Rumur
///
/// @param out Stream to print library path to
/// @param filename Library name to search for
/// @return 0 on success
int print_file_name(std::ostream &out, const char *filename);

/// print install prefix
///
/// @param out Stream to print install prefix to
/// @return 0 on success
int print_install_prefix(std::ostream &out);

/// print flags to pass to the C++ linker when using librumur
///
/// @param out Stream to print library path to
/// @return 0 on success
int print_ldflags(std::ostream &out);

/// print RC setup script
///
/// @param out Stream to print script to
/// @return 0 on success
int print_rc(std::ostream &out);
