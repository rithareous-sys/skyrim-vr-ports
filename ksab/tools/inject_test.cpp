// Kagura Style Armor Break (KSAB) - desk test of the 1.3.0 shader injection (src/ShaderInjectCore.h), not part of the mod.
// Copyright (C) 2026 miyata0105
// SPDX-License-Identifier: GPL-3.0-or-later
//
// usage: inject_test <Lighting.hlsl or Utility.hlsl> <out file>
// Writes what KSAB would hand to the shader compiler for that file. Prints one line: INJECTED [tolerant] / ALREADY / FAILED <why>.
// Exit code 0 injected, 1 already patched, 2 not injected, 3 usage or file error.
// Build: cl /std:c++20 /EHsc /O2 /utf-8 /I ..\src inject_test.cpp
#include "ShaderInjectCore.h"

#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>

int main(int argc, char** argv)
{
	if (argc != 3) {
		std::cerr << "usage: inject_test <Lighting.hlsl or Utility.hlsl> <out file>\n";
		return 3;
	}
	auto file = KSABInject::Classify(argv[1]);
	if (!file) {
		std::cerr << "not Lighting.hlsl / Utility.hlsl: " << argv[1] << '\n';
		return 3;
	}
	std::ifstream in(argv[1], std::ios::binary);
	if (!in) {
		std::cerr << "cannot read " << argv[1] << '\n';
		return 3;
	}
	const std::string src((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	const auto        r = KSABInject::Inject(*file, src);
	if (r.alreadyPatched) {
		std::cout << "ALREADY\n";
		return 1;
	}
	if (!r.injected) {
		std::cout << "FAILED " << r.note << '\n';
		return 2;
	}
	std::ofstream out(argv[2], std::ios::binary | std::ios::trunc);
	out.write(r.text.data(), static_cast<std::streamsize>(r.text.size()));
	std::cout << "INJECTED" << (r.tolerant ? " tolerant" : "") << '\n';
	return 0;
}
