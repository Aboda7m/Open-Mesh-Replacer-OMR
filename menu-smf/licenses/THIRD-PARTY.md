OMR-Menu-SMF: what it contains from others
==========================================

This add-on is a separate DLL. None of the following is in OpenMeshReplacer.dll. The add-on's own code is part of
Open Mesh Replacer and under the same licence (GPL-3.0-or-later).

1. SKSEMenuFramework.h (compiled into OMR-Menu-SMF.dll)
   The header through which a plugin calls SKSE Menu Framework. Taken unchanged from
   https://github.com/QTR-Modding/SKSE-Menu-Framework-3-API (commit 1dcb701).
   Licence: GNU Lesser General Public License, version 2.1 (LGPL-2.1.txt next to this file). You may change this add-on
   for your own use and reverse engineer it to debug such changes; its whole source, with that header and
   the build script, is in source.zip next to this file.

   SKSE Menu Framework itself (SKSEMenuFramework.dll, GPL-3.0) is NOT included. It is a mod of its own that you install
   yourself; this add-on finds it in the running game.

2. JSON for Modern C++ (nlohmann/json), compiled in. MIT licence, Copyright (c) 2013-2023 Niels Lohmann.

3. The few SKSE plugin structures in src/main.cpp are the public plugin interface of SKSE64, written out by hand and
   checked against CommonLibSSE-NG (MIT). No SKSE or CommonLibSSE source is compiled in.

Everything else in src/ was written for Open Mesh Replacer.
