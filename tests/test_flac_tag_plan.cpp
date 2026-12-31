// SPDX-License-Identifier: LGPL-2.1-or-later
// The planner of the changes per tag in a native FLAC file.  The expected files are the vectors of the independent reference, tools/check/flac_reference.py
// --vectors-tags (name and name_input), or files of the test builder written by hand from the rules; the tags are read back through the reader, since the
// verifier compares bytes of the plan and not tags.
#include "catch2/catch_amalgamated.hpp"

#include "config/values.hpp"
#include "session/tag_edits.hpp"
#include "support/flac_write_checks.hpp"
#include "write/flac_tag_plan.hpp"
#include "write/verify_plan.hpp"

#include <ag4/ag4.h>

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace ag4;
using namespace flacwrite;

namespace mb = testsupport::mpegb;
using writecheck::ape_tag;
using writecheck::id3v1_tag;
using writecheck::id3v2_tag;
using writecheck::slice;

namespace {

struct Vector {
    const char* name;
    const char* hex;
};

// The output of `flac_reference.py --vectors-tags`: the vectors of the cases below and their inputs.
const Vector kVectors[] = {
    {"remove_comment_in_place",
     "664c61430000002200c000c00001890001890ac440f00000018088c07a6e4a2a70ec1b86bf7ad62b9c9a8100007c0000000000000000000000000000000000000000000000000000000000"
     "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000fff81008008002fc18fc3dfc62fc87fcacfcd1fcf6fd1bfd40fd65fd8afdaffdd4fdf9fe1efe43fe68fe8dfeb2fed7fefcff21ff46ff6b"
     "ff90ffb5ffdaffff00240049006e009300b800dd01020127014c0171019601bb01e00205022a024f0274029902be02e30308032d03520377039c03c103e6fc3bfc60fc85fcaafccffcf4fd"
     "19fd3efd63fd88fdadfdd2fdf7fe1cfe41fe66fe8bfeb0fed5fefaff1fff44ff69ff8effb3ffd8fffd00220047006c009100b600db01000125014a016f019401b901de02030228024d0272"
     "029702bc02e10306032b03500375039a03bf03e4fc39fc5efc83fca8fccdfcf2fd17fd3cfd61fd86fdabfdd0fdf5fe1afe3ffe64fe89feaefed3fef8ff1dff42ff67ff8cffb1ffd6fffb00"
     "200045006a008f00b400d900fe01230148016d019201b701dc02010226024b0270029502ba02df03040329034e0373039803bd03e2fc37fc5cfc81fca6fccbfcf0fd15fd3afd5ffd84fda9"
     "fdcefdf3fe18fe3dfe62fe87feacfed1fef6ff1bff40ff65ff8affafffd4fff9001e0043f174fff810080187020068008d00b200d700fc01210146016b019001b501da01ff02240249026e"
     "029302b802dd03020327034c0371039603bb03e0fc35fc5afc7ffca4fcc9fceefd13fd38fd5dfd82fda7fdccfdf1fe16fe3bfe60fe85feaafecffef4ff19ff3eff63ff88ffadffd2fff700"
     "1c00410066008b00b000d500fa011f01440169018e01b301d801fd02220247026c029102b602db03000325034a036f039403b903defc33fc58fc7dfca2fcc7fcecfd11fd36fd5bfd80fda5"
     "fdcafdeffe14fe39fe5efe83fea8fecdfef2ff17ff3cff61ff86ffabffd0fff5001a003f0064008900ae00d300f8011d01420167018c01b101d601fb02200245026a028f02b402d902fe03"
     "230348036d039203b703dcfc31fc56fc7bfca0fcc5fceafd0ffd34fd59fd7efda3fdc8fdedfe12fe37fe5cfe81fea6fecbfef0ff15ff3aff5fff84ffa9ffcefff30018003d0062008700ac"
     "00d100f6011b01400165018a01af01d401f9021e02430268028d02b202d702fc03210346036b039003b503dafc2ffc54fc79fc9efcc3211c"},
    {"remove_comment_rebuild",
     "664c61438000002200c000c00001890001890ac440f00000018088c07a6e4a2a70ec1b86bf7ad62b9c9afff81008008002fc18fc3dfc62fc87fcacfcd1fcf6fd1bfd40fd65fd8afdaffdd4"
     "fdf9fe1efe43fe68fe8dfeb2fed7fefcff21ff46ff6bff90ffb5ffdaffff00240049006e009300b800dd01020127014c0171019601bb01e00205022a024f0274029902be02e30308032d03"
     "520377039c03c103e6fc3bfc60fc85fcaafccffcf4fd19fd3efd63fd88fdadfdd2fdf7fe1cfe41fe66fe8bfeb0fed5fefaff1fff44ff69ff8effb3ffd8fffd00220047006c009100b600db"
     "01000125014a016f019401b901de02030228024d0272029702bc02e10306032b03500375039a03bf03e4fc39fc5efc83fca8fccdfcf2fd17fd3cfd61fd86fdabfdd0fdf5fe1afe3ffe64fe"
     "89feaefed3fef8ff1dff42ff67ff8cffb1ffd6fffb00200045006a008f00b400d900fe01230148016d019201b701dc02010226024b0270029502ba02df03040329034e0373039803bd03e2"
     "fc37fc5cfc81fca6fccbfcf0fd15fd3afd5ffd84fda9fdcefdf3fe18fe3dfe62fe87feacfed1fef6ff1bff40ff65ff8affafffd4fff9001e0043f174fff810080187020068008d00b200d7"
     "00fc01210146016b019001b501da01ff02240249026e029302b802dd03020327034c0371039603bb03e0fc35fc5afc7ffca4fcc9fceefd13fd38fd5dfd82fda7fdccfdf1fe16fe3bfe60fe"
     "85feaafecffef4ff19ff3eff63ff88ffadffd2fff7001c00410066008b00b000d500fa011f01440169018e01b301d801fd02220247026c029102b602db03000325034a036f039403b903de"
     "fc33fc58fc7dfca2fcc7fcecfd11fd36fd5bfd80fda5fdcafdeffe14fe39fe5efe83fea8fecdfef2ff17ff3cff61ff86ffabffd0fff5001a003f0064008900ae00d300f8011d0142016701"
     "8c01b101d601fb02200245026a028f02b402d902fe03230348036d039203b703dcfc31fc56fc7bfca0fcc5fceafd0ffd34fd59fd7efda3fdc8fdedfe12fe37fe5cfe81fea6fecbfef0ff15"
     "ff3aff5fff84ffa9ffcefff30018003d0062008700ac00d100f6011b01400165018a01af01d401f9021e02430268028d02b202d702fc03210346036b039003b503dafc2ffc54fc79fc9efc"
     "c3211c"},
    {"remove_pictures",
     "664c61430000002200c000c00001890001890ac440f00000018088c07a6e4a2a70ec1b86bf7ad62b9c9a040000090100000076000000008100007600000000000000000000000000000000"
     "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
     "000000000000000000000000000000000000000000000000000000fff81008008002fc18fc3dfc62fc87fcacfcd1fcf6fd1bfd40fd65fd8afdaffdd4fdf9fe1efe43fe68fe8dfeb2fed7fe"
     "fcff21ff46ff6bff90ffb5ffdaffff00240049006e009300b800dd01020127014c0171019601bb01e00205022a024f0274029902be02e30308032d03520377039c03c103e6fc3bfc60fc85"
     "fcaafccffcf4fd19fd3efd63fd88fdadfdd2fdf7fe1cfe41fe66fe8bfeb0fed5fefaff1fff44ff69ff8effb3ffd8fffd00220047006c009100b600db01000125014a016f019401b901de02"
     "030228024d0272029702bc02e10306032b03500375039a03bf03e4fc39fc5efc83fca8fccdfcf2fd17fd3cfd61fd86fdabfdd0fdf5fe1afe3ffe64fe89feaefed3fef8ff1dff42ff67ff8c"
     "ffb1ffd6fffb00200045006a008f00b400d900fe01230148016d019201b701dc02010226024b0270029502ba02df03040329034e0373039803bd03e2fc37fc5cfc81fca6fccbfcf0fd15fd"
     "3afd5ffd84fda9fdcefdf3fe18fe3dfe62fe87feacfed1fef6ff1bff40ff65ff8affafffd4fff9001e0043f174fff810080187020068008d00b200d700fc01210146016b019001b501da01"
     "ff02240249026e029302b802dd03020327034c0371039603bb03e0fc35fc5afc7ffca4fcc9fceefd13fd38fd5dfd82fda7fdccfdf1fe16fe3bfe60fe85feaafecffef4ff19ff3eff63ff88"
     "ffadffd2fff7001c00410066008b00b000d500fa011f01440169018e01b301d801fd02220247026c029102b602db03000325034a036f039403b903defc33fc58fc7dfca2fcc7fcecfd11fd"
     "36fd5bfd80fda5fdcafdeffe14fe39fe5efe83fea8fecdfef2ff17ff3cff61ff86ffabffd0fff5001a003f0064008900ae00d300f8011d01420167018c01b101d601fb02200245026a028f"
     "02b402d902fe03230348036d039203b703dcfc31fc56fc7bfca0fcc5fceafd0ffd34fd59fd7efda3fdc8fdedfe12fe37fe5cfe81fea6fecbfef0ff15ff3aff5fff84ffa9ffcefff3001800"
     "3d0062008700ac00d100f6011b01400165018a01af01d401f9021e02430268028d02b202d702fc03210346036b039003b503dafc2ffc54fc79fc9efcc3211c"},
    {"comment_and_pictures",
     "664c61430000002200c000c00001890001890ac440f00000018088c07a6e4a2a70ec1b86bf7ad62b9c9a04000014010000007601000000070000005449544c453d62010000400000000000"
     "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000081000031000000000000000000000000"
     "00000000000000000000000000000000000000000000000000000000000000000000000000fff81008008002fc18fc3dfc62fc87fcacfcd1fcf6fd1bfd40fd65fd8afdaffdd4fdf9fe1efe"
     "43fe68fe8dfeb2fed7fefcff21ff46ff6bff90ffb5ffdaffff00240049006e009300b800dd01020127014c0171019601bb01e00205022a024f0274029902be02e30308032d03520377039c"
     "03c103e6fc3bfc60fc85fcaafccffcf4fd19fd3efd63fd88fdadfdd2fdf7fe1cfe41fe66fe8bfeb0fed5fefaff1fff44ff69ff8effb3ffd8fffd00220047006c009100b600db0100012501"
     "4a016f019401b901de02030228024d0272029702bc02e10306032b03500375039a03bf03e4fc39fc5efc83fca8fccdfcf2fd17fd3cfd61fd86fdabfdd0fdf5fe1afe3ffe64fe89feaefed3"
     "fef8ff1dff42ff67ff8cffb1ffd6fffb00200045006a008f00b400d900fe01230148016d019201b701dc02010226024b0270029502ba02df03040329034e0373039803bd03e2fc37fc5cfc"
     "81fca6fccbfcf0fd15fd3afd5ffd84fda9fdcefdf3fe18fe3dfe62fe87feacfed1fef6ff1bff40ff65ff8affafffd4fff9001e0043f174fff810080187020068008d00b200d700fc012101"
     "46016b019001b501da01ff02240249026e029302b802dd03020327034c0371039603bb03e0fc35fc5afc7ffca4fcc9fceefd13fd38fd5dfd82fda7fdccfdf1fe16fe3bfe60fe85feaafecf"
     "fef4ff19ff3eff63ff88ffadffd2fff7001c00410066008b00b000d500fa011f01440169018e01b301d801fd02220247026c029102b602db03000325034a036f039403b903defc33fc58fc"
     "7dfca2fcc7fcecfd11fd36fd5bfd80fda5fdcafdeffe14fe39fe5efe83fea8fecdfef2ff17ff3cff61ff86ffabffd0fff5001a003f0064008900ae00d300f8011d01420167018c01b101d6"
     "01fb02200245026a028f02b402d902fe03230348036d039203b703dcfc31fc56fc7bfca0fcc5fceafd0ffd34fd59fd7efda3fdc8fdedfe12fe37fe5cfe81fea6fecbfef0ff15ff3aff5fff"
     "84ffa9ffcefff30018003d0062008700ac00d100f6011b01400165018a01af01d401f9021e02430268028d02b202d702fc03210346036b039003b503dafc2ffc54fc79fc9efcc3211c"},
    {"remove_comment_in_place_input",
     "664c61430000002200c000c00001890001890ac440f00000018088c07a6e4a2a70ec1b86bf7ad62b9c9a04000014010000007601000000070000005449544c453d61810000640000000000"
     "000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
     "0000000000000000000000000000000000000000fff81008008002fc18fc3dfc62fc87fcacfcd1fcf6fd1bfd40fd65fd8afdaffdd4fdf9fe1efe43fe68fe8dfeb2fed7fefcff21ff46ff6b"
     "ff90ffb5ffdaffff00240049006e009300b800dd01020127014c0171019601bb01e00205022a024f0274029902be02e30308032d03520377039c03c103e6fc3bfc60fc85fcaafccffcf4fd"
     "19fd3efd63fd88fdadfdd2fdf7fe1cfe41fe66fe8bfeb0fed5fefaff1fff44ff69ff8effb3ffd8fffd00220047006c009100b600db01000125014a016f019401b901de02030228024d0272"
     "029702bc02e10306032b03500375039a03bf03e4fc39fc5efc83fca8fccdfcf2fd17fd3cfd61fd86fdabfdd0fdf5fe1afe3ffe64fe89feaefed3fef8ff1dff42ff67ff8cffb1ffd6fffb00"
     "200045006a008f00b400d900fe01230148016d019201b701dc02010226024b0270029502ba02df03040329034e0373039803bd03e2fc37fc5cfc81fca6fccbfcf0fd15fd3afd5ffd84fda9"
     "fdcefdf3fe18fe3dfe62fe87feacfed1fef6ff1bff40ff65ff8affafffd4fff9001e0043f174fff810080187020068008d00b200d700fc01210146016b019001b501da01ff02240249026e"
     "029302b802dd03020327034c0371039603bb03e0fc35fc5afc7ffca4fcc9fceefd13fd38fd5dfd82fda7fdccfdf1fe16fe3bfe60fe85feaafecffef4ff19ff3eff63ff88ffadffd2fff700"
     "1c00410066008b00b000d500fa011f01440169018e01b301d801fd02220247026c029102b602db03000325034a036f039403b903defc33fc58fc7dfca2fcc7fcecfd11fd36fd5bfd80fda5"
     "fdcafdeffe14fe39fe5efe83fea8fecdfef2ff17ff3cff61ff86ffabffd0fff5001a003f0064008900ae00d300f8011d01420167018c01b101d601fb02200245026a028f02b402d902fe03"
     "230348036d039203b703dcfc31fc56fc7bfca0fcc5fceafd0ffd34fd59fd7efda3fdc8fdedfe12fe37fe5cfe81fea6fecbfef0ff15ff3aff5fff84ffa9ffcefff30018003d0062008700ac"
     "00d100f6011b01400165018a01af01d401f9021e02430268028d02b202d702fc03210346036b039003b503dafc2ffc54fc79fc9efcc3211c"},
    {"remove_comment_rebuild_input",
     "664c61430000002200c000c00001890001890ac440f00000018088c07a6e4a2a70ec1b86bf7ad62b9c9a84000014010000007601000000070000005449544c453d61fff81008008002fc18"
     "fc3dfc62fc87fcacfcd1fcf6fd1bfd40fd65fd8afdaffdd4fdf9fe1efe43fe68fe8dfeb2fed7fefcff21ff46ff6bff90ffb5ffdaffff00240049006e009300b800dd01020127014c017101"
     "9601bb01e00205022a024f0274029902be02e30308032d03520377039c03c103e6fc3bfc60fc85fcaafccffcf4fd19fd3efd63fd88fdadfdd2fdf7fe1cfe41fe66fe8bfeb0fed5fefaff1f"
     "ff44ff69ff8effb3ffd8fffd00220047006c009100b600db01000125014a016f019401b901de02030228024d0272029702bc02e10306032b03500375039a03bf03e4fc39fc5efc83fca8fc"
     "cdfcf2fd17fd3cfd61fd86fdabfdd0fdf5fe1afe3ffe64fe89feaefed3fef8ff1dff42ff67ff8cffb1ffd6fffb00200045006a008f00b400d900fe01230148016d019201b701dc02010226"
     "024b0270029502ba02df03040329034e0373039803bd03e2fc37fc5cfc81fca6fccbfcf0fd15fd3afd5ffd84fda9fdcefdf3fe18fe3dfe62fe87feacfed1fef6ff1bff40ff65ff8affafff"
     "d4fff9001e0043f174fff810080187020068008d00b200d700fc01210146016b019001b501da01ff02240249026e029302b802dd03020327034c0371039603bb03e0fc35fc5afc7ffca4fc"
     "c9fceefd13fd38fd5dfd82fda7fdccfdf1fe16fe3bfe60fe85feaafecffef4ff19ff3eff63ff88ffadffd2fff7001c00410066008b00b000d500fa011f01440169018e01b301d801fd0222"
     "0247026c029102b602db03000325034a036f039403b903defc33fc58fc7dfca2fcc7fcecfd11fd36fd5bfd80fda5fdcafdeffe14fe39fe5efe83fea8fecdfef2ff17ff3cff61ff86ffabff"
     "d0fff5001a003f0064008900ae00d300f8011d01420167018c01b101d601fb02200245026a028f02b402d902fe03230348036d039203b703dcfc31fc56fc7bfca0fcc5fceafd0ffd34fd59"
     "fd7efda3fdc8fdedfe12fe37fe5cfe81fea6fecbfef0ff15ff3aff5fff84ffa9ffcefff30018003d0062008700ac00d100f6011b01400165018a01af01d401f9021e02430268028d02b202"
     "d702fc03210346036b039003b503dafc2ffc54fc79fc9efcc3211c"},
    {"remove_pictures_input",
     "664c61430000002200c000c00001890001890ac440f00000018088c07a6e4a2a70ec1b86bf7ad62b9c9a04000009010000007600000000060000310000000300000009696d6167652f706e"
     "6700000000000000000000000000000000000000000000000889504e470d0a1a0a0600002d0000000300000009696d6167652f706e67000000000000000000000000000000000000000000"
     "000004ffd8ffe08100001000000000000000000000000000000000fff81008008002fc18fc3dfc62fc87fcacfcd1fcf6fd1bfd40fd65fd8afdaffdd4fdf9fe1efe43fe68fe8dfeb2fed7fe"
     "fcff21ff46ff6bff90ffb5ffdaffff00240049006e009300b800dd01020127014c0171019601bb01e00205022a024f0274029902be02e30308032d03520377039c03c103e6fc3bfc60fc85"
     "fcaafccffcf4fd19fd3efd63fd88fdadfdd2fdf7fe1cfe41fe66fe8bfeb0fed5fefaff1fff44ff69ff8effb3ffd8fffd00220047006c009100b600db01000125014a016f019401b901de02"
     "030228024d0272029702bc02e10306032b03500375039a03bf03e4fc39fc5efc83fca8fccdfcf2fd17fd3cfd61fd86fdabfdd0fdf5fe1afe3ffe64fe89feaefed3fef8ff1dff42ff67ff8c"
     "ffb1ffd6fffb00200045006a008f00b400d900fe01230148016d019201b701dc02010226024b0270029502ba02df03040329034e0373039803bd03e2fc37fc5cfc81fca6fccbfcf0fd15fd"
     "3afd5ffd84fda9fdcefdf3fe18fe3dfe62fe87feacfed1fef6ff1bff40ff65ff8affafffd4fff9001e0043f174fff810080187020068008d00b200d700fc01210146016b019001b501da01"
     "ff02240249026e029302b802dd03020327034c0371039603bb03e0fc35fc5afc7ffca4fcc9fceefd13fd38fd5dfd82fda7fdccfdf1fe16fe3bfe60fe85feaafecffef4ff19ff3eff63ff88"
     "ffadffd2fff7001c00410066008b00b000d500fa011f01440169018e01b301d801fd02220247026c029102b602db03000325034a036f039403b903defc33fc58fc7dfca2fcc7fcecfd11fd"
     "36fd5bfd80fda5fdcafdeffe14fe39fe5efe83fea8fecdfef2ff17ff3cff61ff86ffabffd0fff5001a003f0064008900ae00d300f8011d01420167018c01b101d601fb02200245026a028f"
     "02b402d902fe03230348036d039203b703dcfc31fc56fc7bfca0fcc5fceafd0ffd34fd59fd7efda3fdc8fdedfe12fe37fe5cfe81fea6fecbfef0ff15ff3aff5fff84ffa9ffcefff3001800"
     "3d0062008700ac00d100f6011b01400165018a01af01d401f9021e02430268028d02b202d702fc03210346036b039003b503dafc2ffc54fc79fc9efcc3211c"},
    {"comment_and_pictures_input",
     "664c61430000002200c000c00001890001890ac440f00000018088c07a6e4a2a70ec1b86bf7ad62b9c9a04000014010000007601000000070000005449544c453d61010000400000000000"
     "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000860000310000000300000009696d6167"
     "652f706e6700000000000000000000000000000000000000000000000889504e470d0a1a0afff81008008002fc18fc3dfc62fc87fcacfcd1fcf6fd1bfd40fd65fd8afdaffdd4fdf9fe1efe"
     "43fe68fe8dfeb2fed7fefcff21ff46ff6bff90ffb5ffdaffff00240049006e009300b800dd01020127014c0171019601bb01e00205022a024f0274029902be02e30308032d03520377039c"
     "03c103e6fc3bfc60fc85fcaafccffcf4fd19fd3efd63fd88fdadfdd2fdf7fe1cfe41fe66fe8bfeb0fed5fefaff1fff44ff69ff8effb3ffd8fffd00220047006c009100b600db0100012501"
     "4a016f019401b901de02030228024d0272029702bc02e10306032b03500375039a03bf03e4fc39fc5efc83fca8fccdfcf2fd17fd3cfd61fd86fdabfdd0fdf5fe1afe3ffe64fe89feaefed3"
     "fef8ff1dff42ff67ff8cffb1ffd6fffb00200045006a008f00b400d900fe01230148016d019201b701dc02010226024b0270029502ba02df03040329034e0373039803bd03e2fc37fc5cfc"
     "81fca6fccbfcf0fd15fd3afd5ffd84fda9fdcefdf3fe18fe3dfe62fe87feacfed1fef6ff1bff40ff65ff8affafffd4fff9001e0043f174fff810080187020068008d00b200d700fc012101"
     "46016b019001b501da01ff02240249026e029302b802dd03020327034c0371039603bb03e0fc35fc5afc7ffca4fcc9fceefd13fd38fd5dfd82fda7fdccfdf1fe16fe3bfe60fe85feaafecf"
     "fef4ff19ff3eff63ff88ffadffd2fff7001c00410066008b00b000d500fa011f01440169018e01b301d801fd02220247026c029102b602db03000325034a036f039403b903defc33fc58fc"
     "7dfca2fcc7fcecfd11fd36fd5bfd80fda5fdcafdeffe14fe39fe5efe83fea8fecdfef2ff17ff3cff61ff86ffabffd0fff5001a003f0064008900ae00d300f8011d01420167018c01b101d6"
     "01fb02200245026a028f02b402d902fe03230348036d039203b703dcfc31fc56fc7bfca0fcc5fceafd0ffd34fd59fd7efda3fdc8fdedfe12fe37fe5cfe81fea6fecbfef0ff15ff3aff5fff"
     "84ffa9ffcefff30018003d0062008700ac00d100f6011b01400165018a01af01d401f9021e02430268028d02b202d702fc03210346036b039003b503dafc2ffc54fc79fc9efcc3211c"},
};

Bytes from_hex(std::string_view s) {
    auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    Bytes out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) out.push_back(static_cast<std::byte>(digit(s[i]) * 16 + digit(s[i + 1])));
    return out;
}

Bytes vec(const std::string& name) {
    for (const Vector& v : kVectors)
        if (name == v.name) return from_hex(v.hex);
    throw std::runtime_error("no vector " + name);
}

ConfigValues config_of(int32_t strategy = AG4_WRITE_AUTO, int64_t padding = 4096) {
    ConfigValues c;
    c.assign_int(AG4_OPT_WRITE, strategy);
    c.assign_int(AG4_OPT_PADDING_FLAC, padding);
    c.validate();
    return c;
}

const uint64_t kNewTag = uint64_t{1} << 40;   // a provisional ID, of no tag of the model

uint64_t id_of(const Flac& f, TagType type) {
    for (const TagInstance& t : f.model().tags)
        if (t.type == type) return t.id;
    FAIL("the file has no tag of the type");
    return 0;
}

void set_field(TagEdits& e, uint64_t id, Field field, const std::string& value) { e.of(id).changes.emplace_back(FieldEdit{field, value}); }

// The Vorbis comment block of the builder with the vendor "v" and one field; `title` is written as TITLE=.
fb::Block comment(const std::string& title) { return fb::vorbis_comment("v", {"TITLE=" + title}); }

fb::Block picture_block() { return fb::picture(3, "image/png", "", 1, 1, 24, 0, Bytes{std::byte{0x89}, std::byte{0x50}, std::byte{0x4E}, std::byte{0x47}}); }

// The value of the title of the tag of `type` in the file as the reader sees it, through the C API; empty: no such tag or field.
std::string title_of(const Flac& f, TagType type) {
    for (const TagInstance& t : f.model().tags) {
        if (t.type != type) continue;
        char buf[512] = {};
        int32_t needed = 0;
        if (ag4_get_tag_field(f.file, static_cast<int64_t>(t.id), AG4_FIELD_TITLE, buf, sizeof buf, &needed, nullptr) != AG4_OK) return {};
        return buf;
    }
    return {};
}

WritePlan plan_of(const Flac& f, const TagEdits& e, const ConfigValues& c = ConfigValues()) {
    const MemorySource src = f.source();
    return plan_flac_tags(f.model(), src, e, c);
}

// The file of the plan; the plan accounts for every byte and verifies, the chain of the new file (at `flac_at`) is valid.
Bytes applied(const Flac& f, const WritePlan& p, uint64_t flac_at = 0) {
    INFO(writecheck::describe(p));
    CHECK(writecheck::accounts_for_every_byte(p));
    AudioRanges audio = f.model().audio_ranges;
    audio.exact = true;
    CHECK_NOTHROW(verify_plan(p, f.model(), audio, Limits()));
    const Bytes out = apply_plan(p, f.bytes());
    CHECK(chain_is_valid(parse_chain(out, flac_at)));
    return out;
}

size_t count_kind(const WritePlan& p, StepKind k) {
    return static_cast<size_t>(std::count_if(p.steps.begin(), p.steps.end(), [&](const Step& s) { return s.kind == k; }));
}

bool has(const std::vector<std::string>& lines, const std::string& text) { return std::find(lines.begin(), lines.end(), text) != lines.end(); }

std::vector<uint8_t> types_of(const Bytes& file, uint64_t flac_at = 0) {
    std::vector<uint8_t> out;
    for (const ChainBlock& b : parse_chain(file, flac_at).blocks) out.push_back(b.type);
    return out;
}

}  // namespace

TEST_CASE("flac tag plan: Title set in the comment with padding behind is in place and only the window changes", "[flac-tag-plan]") {
    const Flac f(flac_stream({comment("a"), fb::padding(100)}));
    TagEdits e;
    set_field(e, id_of(f, TagType::VorbisComment), Field::Title, "hello");
    const WritePlan p = plan_of(f, e);
    CHECK(p.mode == PlanMode::InPlace);
    const Bytes out = applied(f, p);
    CHECK(out == flac_stream({comment("hello"), fb::padding(96)}));   // the body grows by 4 bytes, the padding gives them up
    CHECK(out.size() == f.bytes().size());
    const Flac back(out);
    CHECK(title_of(back, TagType::VorbisComment) == "hello");
}

TEST_CASE("flac tag plan: the infos and warnings of the codec reach the plan", "[flac-tag-plan]") {
    const Flac f(flac_stream({fb::vorbis_comment("v", {"YEAR=1999"}), fb::padding(100)}));
    TagEdits e;
    set_field(e, id_of(f, TagType::VorbisComment), Field::Year, "2001");
    const WritePlan p = plan_of(f, e);
    CHECK(has(p.infos, "the field YEAR was replaced by DATE"));
    const Flac back(applied(f, p));
    REQUIRE(back.vorbis_tag() != nullptr);
    const std::vector<Item>& items = back.vorbis_tag()->items;
    CHECK(std::none_of(items.begin(), items.end(), [](const Item& i) { return i.key == "YEAR"; }));
    const auto date = std::find_if(items.begin(), items.end(), [](const Item& i) { return i.key == "DATE"; });
    REQUIRE(date != items.end());
    CHECK(date->texts == std::vector<std::string>{"2001"});
}

TEST_CASE("flac tag plan: the comment removed leaves room in place", "[flac-tag-plan]") {
    const Flac f(vec("remove_comment_in_place_input"));
    TagEdits e;
    e.remove_tag(id_of(f, TagType::VorbisComment));
    const WritePlan p = plan_of(f, e, config_of());
    CHECK(p.mode == PlanMode::InPlace);
    CHECK(p.warnings.empty());
    const Bytes out = applied(f, p);
    CHECK(out == vec("remove_comment_in_place"));
    const Flac back(out);
    CHECK(back.vorbis_tag() == nullptr);
}

TEST_CASE("flac tag plan: the comment removed with a rebuild and PaddingFlac 0", "[flac-tag-plan]") {
    const Flac f(vec("remove_comment_rebuild_input"));
    TagEdits e;
    e.remove_tag(id_of(f, TagType::VorbisComment));
    const WritePlan p = plan_of(f, e, config_of(AG4_WRITE_ALWAYS_REBUILD, 0));
    CHECK(p.mode == PlanMode::Rebuild);
    const Bytes out = applied(f, p);
    CHECK(out == vec("remove_comment_rebuild"));
    const Flac back(out);
    CHECK(back.vorbis_tag() == nullptr);
}

TEST_CASE("flac tag plan: the comment removed in front of a second comment block warns with its offset (Q14)", "[flac-tag-plan]") {
    const Flac f(flac_stream({comment("a"), fb::vorbis_comment("w", {"TITLE=second"}), fb::padding(10)}));
    const uint64_t second = parse_chain(f.bytes()).blocks[2].offset;
    CHECK(second == 66);   // fLaC 4, STREAMINFO 4 + 34, the first comment 4 + 20
    TagEdits e;
    e.remove_tag(id_of(f, TagType::VorbisComment));
    const WritePlan p = plan_of(f, e);
    REQUIRE(p.warnings.size() == 1);
    CHECK(p.warnings[0] == "a second VORBIS_COMMENT block at offset 66 will be read as the comment");
    const Bytes out = applied(f, p);
    CHECK(out == flac_stream({fb::padding(20), fb::vorbis_comment("w", {"TITLE=second"}), fb::padding(10)}));   // the 24 bytes of the block become one PADDING block
    const Flac back(out);
    CHECK(title_of(back, TagType::VorbisComment) == "second");
}

TEST_CASE("flac tag plan: a new comment goes behind STREAMINFO, over the padding that starts there", "[flac-tag-plan]") {
    const Flac f(flac_stream({fb::padding(100), fb::application("abcd", Bytes(8, std::byte{7}))}));
    TagEdits e;
    e.add_new(kNewTag, TagType::VorbisComment);
    set_field(e, kNewTag, Field::Title, "new");
    const WritePlan p = plan_of(f, e);
    const Bytes out = applied(f, p);
    CHECK(types_of(out) == std::vector<uint8_t>{0, 4, 1, 2});
    const Chain c = parse_chain(out);
    const Flac back(out);
    REQUIRE(back.vorbis_tag() != nullptr);
    CHECK(title_of(back, TagType::VorbisComment) == "new");
    CHECK(out.size() == f.bytes().size());   // the room of 104 bytes holds the new block and what is left of the padding
    CHECK(c.blocks[1].length + 4 + c.blocks[2].length + 4 == 104);
    CHECK(slice(out, c.blocks[3].offset, out.size() - c.blocks[3].offset) == slice(f.bytes(), parse_chain(f.bytes()).blocks[2].offset, f.bytes().size() - parse_chain(f.bytes()).blocks[2].offset));
}

TEST_CASE("flac tag plan: a new comment in a file with only STREAMINFO moves the last flag", "[flac-tag-plan]") {
    const Flac f(flac_stream({}));
    TagEdits e;
    e.add_new(kNewTag, TagType::VorbisComment);
    set_field(e, kNewTag, Field::Title, "new");
    const WritePlan p = plan_of(f, e, config_of(AG4_WRITE_AUTO, 0));
    CHECK(p.mode == PlanMode::Rebuild);
    const Bytes out = applied(f, p);
    CHECK(types_of(out) == std::vector<uint8_t>{0, 4});
    const Flac back(out);
    CHECK(title_of(back, TagType::VorbisComment) == "new");
}

TEST_CASE("flac tag plan: removed and new in one set is one window at the old place, without the Q14 warning (P7)", "[flac-tag-plan]") {
    const Flac f(flac_stream({fb::padding(30), fb::application("abcd", Bytes(8, std::byte{7})), comment("a"), fb::padding(200), fb::vorbis_comment("w", {"TITLE=second"})}));
    TagEdits e;
    e.remove_tag(id_of(f, TagType::VorbisComment));
    e.add_new(kNewTag, TagType::VorbisComment);
    set_field(e, kNewTag, Field::Title, "fresh");
    const WritePlan p = plan_of(f, e);
    CHECK(p.mode == PlanMode::InPlace);
    CHECK(p.warnings.empty());
    const Bytes out = applied(f, p);
    CHECK(types_of(out) == std::vector<uint8_t>{0, 1, 2, 4, 1, 4});   // the old place, not behind STREAMINFO
    // the blocks not named keep their payloads, and the frames their bytes
    const Chain before_chain = parse_chain(f.bytes()), after_chain = parse_chain(out);
    for (const size_t i : {size_t{0}, size_t{1}, size_t{2}, size_t{5}}) {
        REQUIRE(after_chain.blocks[i].length == before_chain.blocks[i].length);
        CHECK(slice(out, after_chain.blocks[i].offset + 4, after_chain.blocks[i].length) == slice(f.bytes(), before_chain.blocks[i].offset + 4, before_chain.blocks[i].length));
    }
    CHECK(slice(out, after_chain.audio_start, out.size() - after_chain.audio_start) == slice(f.bytes(), before_chain.audio_start, f.bytes().size() - before_chain.audio_start));
    const Flac back(out);
    CHECK(title_of(back, TagType::VorbisComment) == "fresh");
}

TEST_CASE("flac tag plan: a picture run is removed as one window", "[flac-tag-plan]") {
    const Flac f(vec("remove_pictures_input"));
    TagEdits e;
    e.remove_tag(id_of(f, TagType::FlacPictures));
    const WritePlan p = plan_of(f, e, config_of());
    CHECK(p.mode == PlanMode::InPlace);
    const Bytes out = applied(f, p);
    CHECK(out == vec("remove_pictures"));
    const Flac back(out);
    CHECK(std::none_of(back.model().tags.begin(), back.model().tags.end(), [](const TagInstance& t) { return t.type == TagType::FlacPictures; }));
    CHECK(back.vorbis_tag() != nullptr);
}

TEST_CASE("flac tag plan: comment and pictures in one save", "[flac-tag-plan]") {
    const Flac f(vec("comment_and_pictures_input"));
    TagEdits e;
    e.remove_tag(id_of(f, TagType::FlacPictures));
    set_field(e, id_of(f, TagType::VorbisComment), Field::Title, "b");
    const WritePlan p = plan_of(f, e, config_of());
    CHECK(p.mode == PlanMode::InPlace);
    const Bytes out = applied(f, p);
    CHECK(out == vec("comment_and_pictures"));
    const Flac back(out);
    CHECK(title_of(back, TagType::VorbisComment) == "b");
    CHECK(std::none_of(back.model().tags.begin(), back.model().tags.end(), [](const TagInstance& t) { return t.type == TagType::FlacPictures; }));
}

TEST_CASE("flac tag plan: a new comment directly in front of a picture run that goes", "[flac-tag-plan]") {
    const Flac f(flac_stream({picture_block(), fb::application("abcd", Bytes(8, std::byte{7}))}));
    TagEdits e;
    e.remove_tag(id_of(f, TagType::FlacPictures));
    e.add_new(kNewTag, TagType::VorbisComment);
    set_field(e, kNewTag, Field::Title, "new");
    const WritePlan p = plan_of(f, e, config_of(AG4_WRITE_AUTO, 0));
    const Bytes out = applied(f, p);
    CHECK(types_of(out) == std::vector<uint8_t>{0, 4, 1, 2});   // the insertion, then the run as room (P5, the windows in chain order)
    const Flac back(out);
    CHECK(title_of(back, TagType::VorbisComment) == "new");
    CHECK(std::none_of(back.model().tags.begin(), back.model().tags.end(), [](const TagInstance& t) { return t.type == TagType::FlacPictures; }));
}

TEST_CASE("flac tag plan: a comment window directly followed by a picture run that goes", "[flac-tag-plan]") {
    const Flac f(flac_stream({comment("a"), picture_block(), fb::application("abcd", Bytes(8, std::byte{7}))}));
    TagEdits e;
    e.remove_tag(id_of(f, TagType::FlacPictures));
    set_field(e, id_of(f, TagType::VorbisComment), Field::Title, "b");
    const WritePlan p = plan_of(f, e, config_of());
    const Bytes out = applied(f, p);
    const size_t room = static_cast<size_t>(parse_chain(f.bytes()).blocks[2].length);   // the PICTURE block: its header becomes the PADDING header
    CHECK(out == flac_stream({comment("b"), fb::padding(room), fb::application("abcd", Bytes(8, std::byte{7}))}));
}

TEST_CASE("flac tag plan: a picture run in front of the comment: the windows go to the layout in chain order", "[flac-tag-plan]") {
    const Flac f(flac_stream({picture_block(), comment("a"), fb::padding(8)}));
    TagEdits e;
    e.remove_tag(id_of(f, TagType::FlacPictures));
    set_field(e, id_of(f, TagType::VorbisComment), Field::Title, "b");
    const Bytes out = applied(f, plan_of(f, e));
    const size_t room = static_cast<size_t>(parse_chain(f.bytes()).blocks[1].length);
    CHECK(out == flac_stream({fb::padding(room), comment("b"), fb::padding(8)}));
}

TEST_CASE("flac tag plan: the tags around the stream", "[flac-tag-plan]") {
    const Bytes v2 = id3v2_tag(1024, "Old title", "Old artist");
    const Bytes v1 = id3v1_tag("V1 title", "V1 artist");
    const Bytes stream = flac_stream({comment("a"), fb::padding(16)});
    const Bytes ape = ape_tag("Title", "Old ape");

    SECTION("the ID3v2 tag set within its old length, the ID3v1 tag removed") {
        const Flac f(mb::cat({v2, stream, v1}));
        TagEdits e;
        set_field(e, id_of(f, TagType::Id3v2_3), Field::Title, "New");
        e.remove_tag(id_of(f, TagType::Id3v1));
        const WritePlan p = plan_of(f, e);
        CHECK(p.mode == PlanMode::Rebuild);   // a removal is never in place
        const Bytes out = applied(f, p, v2.size());
        REQUIRE(out.size() == v2.size() + stream.size());
        CHECK(slice(out, v2.size(), stream.size()) == stream);
        const Flac back(out);
        CHECK(title_of(back, TagType::Id3v2_3) == "New");
        CHECK(title_of(back, TagType::VorbisComment) == "a");
        CHECK(title_of(back, TagType::Id3v1).empty());
        CHECK(std::none_of(back.model().tags.begin(), back.model().tags.end(), [](const TagInstance& t) { return t.type == TagType::Id3v1; }));
    }

    SECTION("the ID3v2 tag alone stays in place") {
        const Flac f(mb::cat({v2, stream, v1}));
        TagEdits e;
        set_field(e, id_of(f, TagType::Id3v2_3), Field::Title, "New");
        const WritePlan p = plan_of(f, e);
        CHECK(p.mode == PlanMode::InPlace);
        const Bytes out = applied(f, p, v2.size());
        CHECK(slice(out, v2.size(), stream.size() + v1.size()) == mb::cat({stream, v1}));
    }

    SECTION("an APE tag behind the frames whose Title changes") {
        const Flac f(mb::cat({stream, ape, v1}));
        TagEdits e;
        set_field(e, id_of(f, TagType::Ape2), Field::Title, "New ape value");
        const WritePlan p = plan_of(f, e);
        const Bytes out = applied(f, p);
        CHECK(out == mb::cat({stream, ape_tag("Title", "New ape value"), v1}));
        const Flac back(out);
        CHECK(title_of(back, TagType::Ape2) == "New ape value");
        CHECK(title_of(back, TagType::Id3v1) == "V1 title");
    }

    SECTION("the Lyrics3 tag left without the ID3v1 tag behind it warns") {
        const std::string lyr = "LYRICSBEGINLYR00005hello";
        const std::string size = std::string(6 - std::to_string(lyr.size()).size(), '0') + std::to_string(lyr.size());
        const Bytes lyrics = mb::text(lyr + size + "LYRICS200");
        const Flac f(mb::cat({stream, lyrics, id3v1_tag()}));
        TagEdits e;
        e.remove_tag(id_of(f, TagType::Id3v1));
        const WritePlan p = plan_of(f, e);
        CHECK(has(p.warnings, "the Lyrics3 tag stays without the ID3v1 tag behind it, where players look for it"));
        CHECK(applied(f, p) == mb::cat({stream, lyrics}));
    }

    SECTION("check B: a tag at the end that the reader would find elsewhere is refused") {
        // Lyrics3 v2 of 200 bytes that hold "TAG" 128 bytes before their end: without the ID3v1 tag behind them the reader would take that for an ID3v1 tag
        std::string text(166, 'l');
        text.replace(53, 3, "TAG");
        const std::string fields = "LYRICSBEGINLYR00166" + text;
        const Bytes lyrics = mb::text(fields + "000" + std::to_string(fields.size()) + "LYRICS200");
        REQUIRE(lyrics.size() == 200);
        const Flac f(mb::cat({stream, lyrics, v1}));
        TagEdits e;
        e.remove_tag(id_of(f, TagType::Id3v1));
        std::string message;
        CHECK(status_of([&] { (void)plan_of(f, e); }, &message) == AG4_VALUE_NOT_REPRESENTABLE);
        CHECK(message == "the tags at the end of the file would not read back as written");
    }
}

TEST_CASE("flac tag plan: check B starts at the first frame, as the reader's scan: a LYRICSBEGIN in the new comment pairs with nothing (P8)", "[flac-tag-plan]") {
    // the bytes behind the frames end in LYRICSEND in front of the APE tag; a scan that started in the chain would take the comment for the start of a Lyrics3
    // tag (within the 5100 bytes the scan looks back: the small file of the reference)
    const Flac f(mb::cat({vec("remove_comment_rebuild_input"), mb::text("LYRICSEND"), ape_tag("Title", "Ape title")}));
    TagEdits e;
    set_field(e, id_of(f, TagType::VorbisComment), Field::Title, "xLYRICSBEGINx");
    const Flac back(applied(f, plan_of(f, e)));
    CHECK(title_of(back, TagType::VorbisComment) == "xLYRICSBEGINx");
    CHECK(title_of(back, TagType::Ape2) == "Ape title");
}

TEST_CASE("flac tag plan: a set to the value the field has copies the block and tells so", "[flac-tag-plan]") {
    const Flac f(flac_stream({comment("a"), fb::padding(100)}));
    TagEdits e;
    set_field(e, id_of(f, TagType::VorbisComment), Field::Title, "a");
    const WritePlan p = plan_of(f, e);
    CHECK(count_kind(p, StepKind::Emit) == 0);
    CHECK(count_kind(p, StepKind::Removed) == 0);
    CHECK(has(p.infos, "the changes leave the fields of the Vorbis comment as they are: the block was copied"));
    CHECK(p.mode == PlanMode::InPlace);
    CHECK(applied(f, p) == f.bytes());
}

TEST_CASE("flac tag plan: an entry without changes copies the block, also a damaged one", "[flac-tag-plan]") {
    const Flac f(flac_stream({fb::vorbis_comment("v", {"TITLE=Old"}, 5), fb::padding(10)}));
    TagEdits e;
    (void)e.of(id_of(f, TagType::VorbisComment));
    const WritePlan p = plan_of(f, e);
    CHECK(count_kind(p, StepKind::Emit) == 0);
    CHECK(p.mode == PlanMode::InPlace);
}

TEST_CASE("flac tag plan: a damaged comment can be removed but not changed", "[flac-tag-plan]") {
    const Bytes data = flac_stream({fb::vorbis_comment("v", {"TITLE=Old"}, 5), fb::padding(10)});   // declares 5 fields, has 1
    const Flac f(data);
    REQUIRE(f.vorbis_tag() != nullptr);
    REQUIRE(f.vorbis_tag()->damaged);
    const uint64_t id = f.vorbis_tag()->id;

    SECTION("a change") {
        TagEdits e;
        set_field(e, id, Field::Title, "x");
        std::string message;
        CHECK(status_of([&] { (void)plan_of(f, e); }, &message) == AG4_UNSUPPORTED);
        CHECK(message == "the Vorbis comment is damaged: it is not rewritten");
    }
    SECTION("the removal") {
        TagEdits e;
        e.remove_tag(id);
        const WritePlan p = plan_of(f, e);
        const Bytes out = applied(f, p);
        CHECK(types_of(out) == std::vector<uint8_t>{0, 1});
        CHECK(out.size() == data.size());
        // the window (comment and padding) is one PADDING block; everything else, STREAMINFO and the frames, is as it was
        const Chain c = parse_chain(data);
        CHECK(out == flac_stream({fb::padding(static_cast<size_t>(c.audio_start - c.blocks[1].offset - 4))}));
        CHECK(slice(out, c.audio_start, out.size() - c.audio_start) == slice(data, c.audio_start, data.size() - c.audio_start));
    }
    SECTION("removed and new in one set") {
        TagEdits e;
        e.remove_tag(id);
        e.add_new(kNewTag, TagType::VorbisComment);
        set_field(e, kNewTag, Field::Title, "x");
        const Flac back(applied(f, plan_of(f, e, config_of(AG4_WRITE_AUTO, 0))));
        CHECK_FALSE(back.vorbis_tag()->damaged);
        CHECK(title_of(back, TagType::VorbisComment) == "x");
    }
}

TEST_CASE("flac tag plan: InPlaceOnly refuses with the message of the layout", "[flac-tag-plan]") {
    const Flac f(flac_stream({comment("a")}));
    TagEdits e;
    set_field(e, id_of(f, TagType::VorbisComment), Field::Title, "a value that does not fit");
    std::string message;
    CHECK(status_of([&] { (void)plan_of(f, e, config_of(AG4_WRITE_IN_PLACE_ONLY)); }, &message) == AG4_UNSUPPORTED);
    CHECK(message == "the new Vorbis comment of 48 bytes does not fit the 24 bytes of the comment and its padding: it cannot be written in place");
}

TEST_CASE("flac tag plan: InPlaceOnly refuses a removal around the stream, whose layout is in place", "[flac-tag-plan]") {
    const Flac f(mb::cat({flac_stream({comment("a")}), id3v1_tag()}));
    TagEdits e;
    e.remove_tag(id_of(f, TagType::Id3v1));
    std::string message;
    CHECK(status_of([&] { (void)plan_of(f, e, config_of(AG4_WRITE_IN_PLACE_ONLY)); }, &message) == AG4_UNSUPPORTED);
    CHECK_FALSE(message.empty());
}

TEST_CASE("flac tag plan: AlwaysRebuild rewrites and never writes in place", "[flac-tag-plan]") {
    const Flac f(flac_stream({comment("a"), fb::padding(100)}));
    TagEdits e;
    set_field(e, id_of(f, TagType::VorbisComment), Field::Title, "b");
    const WritePlan p = plan_of(f, e, config_of(AG4_WRITE_ALWAYS_REBUILD, 100));   // the same length as before, and still a rebuild
    CHECK(p.mode == PlanMode::Rebuild);
    CHECK(applied(f, p) == flac_stream({comment("b"), fb::padding(100)}));
}

TEST_CASE("flac tag plan: what the API refuses is an internal error here", "[flac-tag-plan]") {
    const Flac f(flac_stream({comment("a"), picture_block(), fb::padding(4)}));
    SECTION("a change of the pictures") {
        TagEdits e;
        set_field(e, id_of(f, TagType::FlacPictures), Field::Title, "x");
        CHECK(status_of([&] { (void)plan_of(f, e); }) == AG4_INTERNAL);
    }
    SECTION("a new tag of another type") {
        const Flac g(flac_stream({}));   // no comment that would refuse a new tag for another reason
        for (const TagType type : {TagType::Id3v2_2, TagType::Lyrics3v2, TagType::RiffInfo}) {   // the tags around the stream are made since A2
            TagEdits e;
            e.add_new(kNewTag, type);
            CHECK(status_of([&] { (void)plan_of(g, e); }) == AG4_INTERNAL);
        }
    }
    SECTION("a new comment beside one that stays") {
        TagEdits e;
        e.add_new(kNewTag, TagType::VorbisComment);
        CHECK(status_of([&] { (void)plan_of(f, e); }) == AG4_INTERNAL);
    }
    SECTION("two new comments") {
        const Flac g(flac_stream({}));
        TagEdits e;
        e.add_new(kNewTag, TagType::VorbisComment);
        e.add_new(kNewTag + 1, TagType::VorbisComment);
        CHECK(status_of([&] { (void)plan_of(g, e); }) == AG4_INTERNAL);
    }
}

TEST_CASE("flac tag plan: an empty set copies everything", "[flac-tag-plan]") {
    const Flac f(flac_stream({comment("a"), picture_block(), fb::padding(4)}));
    const WritePlan p = plan_of(f, TagEdits{});
    CHECK(p.mode == PlanMode::InPlace);
    CHECK(count_kind(p, StepKind::Emit) == 0);
    CHECK(applied(f, p) == f.bytes());
}

TEST_CASE("flac tag plan: a window without an in-place layout is a rebuild even when its bytes keep the old length (P5)", "[flac-tag-plan]") {
    // the window is 128 bytes, the new comment 28: 96 bytes of padding are left, above MaxPadding, so that the window has no in-place layout; PaddingFlac is 96, so the
    // rebuilt window has the old length.  The options are set without ConfigValues::validate, which refuses a PaddingFlac above MaxPadding at the API.
    const Flac f(flac_stream({comment("a"), fb::padding(100)}));
    TagEdits e;
    set_field(e, id_of(f, TagType::VorbisComment), Field::Title, "hello");
    ConfigValues c;
    c.assign_int(AG4_OPT_PADDING_FLAC, 96);
    c.assign_int(AG4_OPT_MAX_PADDING, 50);
    const WritePlan p = plan_of(f, e, c);
    CHECK(p.mode == PlanMode::Rebuild);
    CHECK(applied(f, p) == flac_stream({comment("hello"), fb::padding(96)}));
}

TEST_CASE("flac tag plan: the comment between two picture runs removed under a rebuild with PaddingFlac 0 leaves two runs (P12, the run join of 4a)", "[flac-tag-plan][picture]") {
    // before Task 4a of the pictures plan the comment's window vanished and the two runs read back as one FlacPictures tag
    const auto pictures = [](const Flac& g) {
        return std::count_if(g.model().tags.begin(), g.model().tags.end(), [](const TagInstance& t) { return t.type == TagType::FlacPictures; });
    };
    const Flac f(flac_stream({picture_block(), comment("a"), picture_block()}));
    REQUIRE(pictures(f) == 2);
    SECTION("the comment alone: an empty PADDING block between the runs") {
        TagEdits e;
        e.remove_tag(id_of(f, TagType::VorbisComment));
        const WritePlan p = plan_of(f, e, config_of(AG4_WRITE_ALWAYS_REBUILD, 0));
        const Bytes out = applied(f, p);
        CHECK(out == flac_stream({picture_block(), fb::padding(0), picture_block()}));
        const Flac back(out);
        CHECK(pictures(back) == 2);
        CHECK(back.vorbis_tag() == nullptr);
    }
    SECTION("the comment and the run behind it: no PICTURE block follows, so no PADDING block is written") {
        TagEdits e;
        e.remove_tag(id_of(f, TagType::VorbisComment));
        for (const TagInstance& t : f.model().tags)
            if (t.type == TagType::FlacPictures && t.range.offset > f.vorbis_tag()->range.offset) e.remove_tag(t.id);
        const Bytes out = applied(f, plan_of(f, e, config_of(AG4_WRITE_ALWAYS_REBUILD, 0)));
        CHECK(out == flac_stream({picture_block()}));
        CHECK(pictures(Flac(out)) == 1);
    }
    SECTION("in place the comment's window becomes a PADDING block, which keeps the runs apart as well") {
        TagEdits e;
        e.remove_tag(id_of(f, TagType::VorbisComment));
        const WritePlan p = plan_of(f, e, config_of(AG4_WRITE_IN_PLACE_ONLY, 0));
        CHECK(p.mode == PlanMode::InPlace);
        const Bytes out = applied(f, p);
        CHECK(types_of(out) == std::vector<uint8_t>{0, 6, 1, 6});
        CHECK(pictures(Flac(out)) == 2);
    }
}

// ---- writing per block (step 5, P12, P13, P18, P20 of the pictures plan): the picture vectors of the reference, flac_reference.py --vectors-pictures, whose
// files plan_chain_tags made from apply_run_changes and new_run_rewrites.  Here the same changes go in as TagEdits, as the calls make them.

namespace {

const Vector kPictureVectors[] = {
#include "support/flac_picture_vectors.inc"
};

Bytes pic_vec(const std::string& name) {
    for (const Vector& v : kPictureVectors)
        if (name == v.name) return from_hex(v.hex);
    throw std::runtime_error("no picture vector " + name);
}

// The added pictures of the reference (PIC_N1, PIC_N2 of flac_reference.py, written there by hand): the type, the media type, the description and the data;
// width, height and depth 0.  The format is what the call would have detected.
ItemChange added(uint64_t id, const char* which) {
    ItemChange c;
    c.op = ItemOp::AddPicture;
    c.target = id;
    c.key = "PICTURE";
    const bool n1 = std::string_view(which) == "N1";
    c.picture.type = n1 ? PictureType::Leaflet : PictureType::Media;
    c.picture.mime = n1 ? "image/jpeg" : "image/png";
    c.picture.format = n1 ? ImageFormat::Jpeg : ImageFormat::Png;
    c.description = n1 ? "n" : "m";
    c.bytes = n1 ? from_hex("ffd8ffe000000000") : from_hex("89504e470d0a1a0a000000");
    return c;
}

uint64_t next_added = kNewTag + 100;

void add_picture(TagEdits& e, uint64_t tag, const char* which) { e.of(tag).changes.emplace_back(added(++next_added, which)); }

// The runs of PICTURE blocks of the model in chain order.
std::vector<const TagInstance*> runs_of(const Flac& f) {
    std::vector<const TagInstance*> out;
    for (const TagInstance& t : f.model().tags)
        if (t.type == TagType::FlacPictures) out.push_back(&t);
    return out;
}

// The removal of the picture `j` of the run `run` (by its item, as ag4_remove_picture makes it, P1).
void remove_picture(TagEdits& e, const Flac& f, size_t run, size_t j) {
    const TagInstance& t = *runs_of(f).at(run);
    ItemChange c;
    c.op = ItemOp::Remove;
    c.target = t.items.at(j).id;
    e.of(t.id).changes.emplace_back(c);
    e.note_removed_item(c.target);
}

ConfigValues pic_config(int32_t strategy, int64_t padding) {
    ConfigValues c;
    c.assign_int(AG4_OPT_WRITE, strategy);
    c.assign_int(AG4_OPT_PADDING_FLAC, padding);
    c.assign_int(AG4_OPT_MAX_PADDING, 0xFFFFFF);   // the default of plan_chain_tags
    c.validate();
    return c;
}

// The runs of adjacent PICTURE blocks of a chain, as the reader forms its tags (Decision 7), counted from the bytes.
size_t run_count(const Bytes& file) {
    size_t runs = 0;
    const Chain c = parse_chain(file);
    for (size_t i = 0; i < c.blocks.size(); ++i)
        if (c.blocks[i].type == 6 && (i == 0 || c.blocks[i - 1].type != 6)) ++runs;
    return runs;
}

struct PicPlanCase {
    const char* name;
    int32_t strategy;
    int64_t padding;
    bool exact;   // false: a new comment, whose vendor string is AG4's and not the reference's "v": every block but the comment's payload is compared
    void (*edits)(TagEdits&, const Flac&);
};

void remove_runs(TagEdits& e, const Flac& f) {
    for (const TagInstance* t : runs_of(f)) e.remove_tag(t->id);
}

void new_run(TagEdits& e, std::initializer_list<const char*> pictures) {
    e.add_new(kNewTag, TagType::FlacPictures);
    for (const char* p : pictures) add_picture(e, kNewTag, p);
}

// What the reference did to each input, as changes per tag (picture_vectors() of flac_reference.py).
const PicPlanCase kPicPlanCases[] = {
    {"pic_remove_last_in_place", AG4_WRITE_AUTO, 4096, true, [](TagEdits& e, const Flac& f) { remove_picture(e, f, 0, 1); }},
    {"pic_remove_middle_rebuild", AG4_WRITE_AUTO, 100, true, [](TagEdits& e, const Flac& f) { remove_picture(e, f, 0, 1); }},
    {"pic_remove_all", AG4_WRITE_AUTO, 4096, true,
     [](TagEdits& e, const Flac& f) {
         remove_picture(e, f, 0, 0);
         remove_picture(e, f, 0, 1);
     }},
    {"pic_add_in_place", AG4_WRITE_AUTO, 4096, true, [](TagEdits& e, const Flac& f) { add_picture(e, runs_of(f)[0]->id, "N1"); }},
    {"pic_add_no_room_rebuild", AG4_WRITE_AUTO, 100, true, [](TagEdits& e, const Flac& f) { add_picture(e, runs_of(f)[0]->id, "N1"); }},
    {"pic_add_rest_zero_before_run", AG4_WRITE_AUTO, 0, true, [](TagEdits& e, const Flac& f) { add_picture(e, runs_of(f)[0]->id, "N1"); }},
    {"pic_remove_and_add", AG4_WRITE_AUTO, 100, true,
     [](TagEdits& e, const Flac& f) {
         remove_picture(e, f, 0, 0);
         add_picture(e, runs_of(f)[0]->id, "N1");
     }},
    {"pic_remove_last_and_add_in_place", AG4_WRITE_AUTO, 4096, true,
     [](TagEdits& e, const Flac& f) {
         remove_picture(e, f, 0, 1);
         add_picture(e, runs_of(f)[0]->id, "N1");
     }},
    {"pic_new_run_comment_kept", AG4_WRITE_AUTO, 4096, true, [](TagEdits& e, const Flac&) { new_run(e, {"N1", "N2"}); }},
    {"pic_new_run_comment_rewritten", AG4_WRITE_AUTO, 4096, true,
     [](TagEdits& e, const Flac& f) {
         new_run(e, {"N1", "N2"});
         set_field(e, id_of(f, TagType::VorbisComment), Field::Title, "b");
     }},
    {"pic_new_run_new_comment", AG4_WRITE_AUTO, 0, false,
     [](TagEdits& e, const Flac&) {
         new_run(e, {"N1", "N2"});   // the run first: its place does not depend on the order of the calls
         e.add_new(kNewTag + 1, TagType::VorbisComment);
         set_field(e, kNewTag + 1, Field::Title, "b");
     }},
    {"pic_new_run_no_comment", AG4_WRITE_AUTO, 0, true, [](TagEdits& e, const Flac&) { new_run(e, {"N1"}); }},
    {"pic_new_run_comment_removed", AG4_WRITE_AUTO, 4096, true,
     [](TagEdits& e, const Flac& f) {
         e.remove_tag(id_of(f, TagType::VorbisComment));
         new_run(e, {"N1", "N2"});
     }},
    {"pic_new_run_all_runs_removed", AG4_WRITE_AUTO, 4096, true,
     [](TagEdits& e, const Flac& f) {
         new_run(e, {"N1"});
         remove_runs(e, f);
     }},
    {"pic_new_run_all_runs_removed_comment_rewritten", AG4_WRITE_AUTO, 4096, true,
     [](TagEdits& e, const Flac& f) {
         set_field(e, id_of(f, TagType::VorbisComment), Field::Title, "b");
         remove_runs(e, f);
         new_run(e, {"N1"});
     }},
    {"pic_new_run_all_runs_removed_comment_removed", AG4_WRITE_AUTO, 4096, true,
     [](TagEdits& e, const Flac& f) {
         e.remove_tag(id_of(f, TagType::VorbisComment));
         remove_runs(e, f);
         new_run(e, {"N1"});
     }},
    {"pic_new_run_all_runs_removed_new_comment", AG4_WRITE_AUTO, 0, false,
     [](TagEdits& e, const Flac& f) {
         remove_runs(e, f);
         new_run(e, {"N1"});
         e.add_new(kNewTag + 1, TagType::VorbisComment);
         set_field(e, kNewTag + 1, Field::Title, "b");
     }},
    {"pic_comment_and_run_windows", AG4_WRITE_AUTO, 100, true,
     [](TagEdits& e, const Flac& f) {
         set_field(e, id_of(f, TagType::VorbisComment), Field::Title, "b");
         add_picture(e, runs_of(f)[0]->id, "N1");
     }},
    {"pic_copy_takes_last_flag", AG4_WRITE_ALWAYS_REBUILD, 0, true, [](TagEdits& e, const Flac& f) { remove_picture(e, f, 0, 1); }},
    {"pic_copy_loses_last_flag", AG4_WRITE_AUTO, 4096, true,
     [](TagEdits& e, const Flac& f) {
         remove_picture(e, f, 0, 1);
         add_picture(e, runs_of(f)[0]->id, "N1");
     }},
    {"pic_run_join_comment_removed", AG4_WRITE_ALWAYS_REBUILD, 0, true, [](TagEdits& e, const Flac& f) { e.remove_tag(id_of(f, TagType::VorbisComment)); }},
    {"pic_run_join_comment_and_run_removed", AG4_WRITE_ALWAYS_REBUILD, 0, true,
     [](TagEdits& e, const Flac& f) {
         e.remove_tag(id_of(f, TagType::VorbisComment));
         e.remove_tag(runs_of(f).at(1)->id);
     }},
    {"pic_run_join_two_windows", AG4_WRITE_ALWAYS_REBUILD, 0, true,
     [](TagEdits& e, const Flac& f) {
         e.remove_tag(id_of(f, TagType::VorbisComment));
         e.remove_tag(runs_of(f).at(1)->id);
     }},
};

// Every block of `got` against `want`: the types, the last flags, the payloads (but that of a VORBIS_COMMENT block), and the frames.
void check_blocks_but_comment(const Bytes& got, const Bytes& want) {
    const Chain g = parse_chain(got), w = parse_chain(want);
    REQUIRE(g.blocks.size() == w.blocks.size());
    for (size_t i = 0; i < g.blocks.size(); ++i) {
        INFO("block " << i);
        CHECK(g.blocks[i].type == w.blocks[i].type);
        CHECK(g.blocks[i].last == w.blocks[i].last);
        if (g.blocks[i].type != 4) CHECK(slice(got, g.blocks[i].offset + 4, g.blocks[i].length) == slice(want, w.blocks[i].offset + 4, w.blocks[i].length));
    }
    CHECK(slice(got, g.audio_start, got.size() - g.audio_start) == slice(want, w.audio_start, want.size() - w.audio_start));
}

ItemChange withdrawn_add() {
    ItemChange c = added(++next_added, "N2");
    c.withdrawn = true;
    c.bytes.clear();
    return c;
}

}  // namespace

TEST_CASE("flac tag plan: the inputs with more than one run of the picture vectors read as one tag per run", "[flac-tag-plan][picture]") {
    const std::pair<const char*, size_t> inputs[] = {{"pic_add_rest_zero_before_run_input", 2}, {"pic_new_run_all_runs_removed_input", 2},
                                                     {"pic_run_join_comment_removed_input", 2}, {"pic_run_join_two_windows_input", 3}};
    for (const auto& [name, runs] : inputs) {
        INFO(name);
        const Flac f(pic_vec(name));
        CHECK(run_count(f.bytes()) == runs);
        CHECK(runs_of(f).size() == runs);
    }
}

TEST_CASE("flac tag plan: every picture vector of the reference through the planner, from the changes the calls make (P12, P13)", "[flac-tag-plan][picture]") {
    for (const PicPlanCase& c : kPicPlanCases) {
        INFO(c.name);
        const Flac f(pic_vec(std::string(c.name) + "_input"));
        TagEdits e;
        c.edits(e, f);
        const WritePlan p = plan_of(f, e, pic_config(c.strategy, c.padding));
        const Bytes out = applied(f, p);
        const Bytes want = pic_vec(c.name);
        if (c.exact) CHECK(out == want);
        else check_blocks_but_comment(out, want);
        // P12: the file reads back with the runs of the reference, each a tag of its own
        const Flac back(out);
        CHECK(runs_of(back).size() == run_count(want));
    }
}

TEST_CASE("flac tag plan: the plan is in place exactly where the windows of the reference keep their layout", "[flac-tag-plan][picture]") {
    const auto mode = [](const char* name, void (*edits)(TagEdits&, const Flac&), int64_t padding) {
        const Flac f(pic_vec(std::string(name) + "_input"));
        TagEdits e;
        edits(e, f);
        return plan_of(f, e, pic_config(AG4_WRITE_AUTO, padding)).mode;
    };
    for (const PicPlanCase& c : kPicPlanCases) {
        if (c.strategy != AG4_WRITE_AUTO) continue;
        INFO(c.name);
        const std::string name = c.name;
        const bool in_place = name == "pic_remove_last_in_place" || name == "pic_remove_all" || name == "pic_add_in_place" || name == "pic_remove_last_and_add_in_place" ||
                              name == "pic_new_run_comment_kept" || name == "pic_new_run_comment_rewritten" || name == "pic_new_run_comment_removed" ||
                              name == "pic_new_run_all_runs_removed" || name == "pic_new_run_all_runs_removed_comment_rewritten" ||
                              name == "pic_new_run_all_runs_removed_comment_removed";   // the in_place column of the layout test, and the three P13 (a) vectors by hand
        CHECK(mode(c.name, c.edits, c.padding) == (in_place ? PlanMode::InPlace : PlanMode::Rebuild));
    }
}

TEST_CASE("flac tag plan: InPlaceOnly refuses a middle removal and an add that would join two runs (P12)", "[flac-tag-plan][picture]") {
    {
        const Flac f(pic_vec("pic_remove_middle_rebuild_input"));   // [SI, VC, A, B, C, PAD 20]: B goes
        TagEdits e;
        remove_picture(e, f, 0, 1);
        std::string message;
        CHECK(status_of([&] { (void)plan_of(f, e, pic_config(AG4_WRITE_IN_PLACE_ONLY, 4096)); }, &message) == AG4_UNSUPPORTED);
        CHECK_THAT(message, Catch::Matchers::ContainsSubstring("moves blocks of the FLAC chain"));
    }
    {
        const Flac f(pic_vec("pic_add_rest_zero_before_run_input"));   // [SI, VC, A, PAD 51, C]: N1 fills the window in front of C
        TagEdits e;
        add_picture(e, runs_of(f)[0]->id, "N1");
        std::string message;
        CHECK(status_of([&] { (void)plan_of(f, e, pic_config(AG4_WRITE_IN_PLACE_ONLY, 4096)); }, &message) == AG4_UNSUPPORTED);
        CHECK_THAT(message, Catch::Matchers::ContainsSubstring("join the two runs"));
    }
}

TEST_CASE("flac tag plan: every block of a run removed and none added removes the run, with an info (P12, Q5)", "[flac-tag-plan][picture]") {
    const Flac f(pic_vec("pic_remove_all_input"));
    TagEdits e;
    remove_picture(e, f, 0, 0);
    remove_picture(e, f, 0, 1);
    const WritePlan p = plan_of(f, e, pic_config(AG4_WRITE_AUTO, 4096));
    CHECK(has(p.infos, "the run of PICTURE blocks holds no block after the changes: it was removed"));
    CHECK(applied(f, p) == pic_vec("pic_remove_all"));
    // the same file as ag4_remove_tag of the run
    TagEdits whole;
    whole.remove_tag(runs_of(f)[0]->id);
    CHECK(applied(f, plan_of(f, whole, pic_config(AG4_WRITE_AUTO, 4096))) == pic_vec("pic_remove_all"));
}

TEST_CASE("flac tag plan: a new run behind a comment whose changes leave it as it is goes in front of the block behind it (P13 b)", "[flac-tag-plan][picture]") {
    const Flac f(pic_vec("pic_new_run_comment_kept_input"));   // [SI, VC TITLE=a, PAD 120]
    TagEdits e;
    set_field(e, id_of(f, TagType::VorbisComment), Field::Title, "a");
    new_run(e, {"N1", "N2"});
    const WritePlan p = plan_of(f, e, pic_config(AG4_WRITE_AUTO, 4096));
    CHECK(has(p.infos, "the changes leave the fields of the Vorbis comment as they are: the block was copied"));
    CHECK(applied(f, p) == pic_vec("pic_new_run_comment_kept"));
}

TEST_CASE("flac tag plan: a new run with the comment removed and a new one in its place goes behind the new comment, in its window (P13 b, P7)", "[flac-tag-plan][picture]") {
    const Flac f(pic_vec("pic_new_run_comment_rewritten_input"));   // [SI, VC TITLE=a, PAD 120]
    TagEdits e;
    e.remove_tag(id_of(f, TagType::VorbisComment));
    e.add_new(kNewTag + 1, TagType::VorbisComment);
    set_field(e, kNewTag + 1, Field::Title, "b");
    new_run(e, {"N1", "N2"});
    const WritePlan p = plan_of(f, e, pic_config(AG4_WRITE_AUTO, 4096));
    CHECK(p.mode == PlanMode::Rebuild);   // AG4's vendor string is longer than the reference's "v": the window of 148 bytes does not hold 40 + 55 + 57
    const Bytes out = applied(f, p);
    // one window: the comment, then the run, then the PADDING block of the rebuild
    CHECK(types_of(out) == std::vector<uint8_t>{0, 4, 6, 6, 1});
    const Chain c = parse_chain(out);
    const Bytes want = pic_vec("pic_new_run_comment_rewritten");
    const Chain w = parse_chain(want);
    CHECK(slice(out, c.blocks[2].offset, 8 + c.blocks[2].length + c.blocks[3].length) == slice(want, w.blocks[2].offset, 8 + w.blocks[2].length + w.blocks[3].length));
    const Flac back(out);
    CHECK(title_of(back, TagType::VorbisComment) == "b");
    CHECK(runs_of(back).size() == 1);
}

TEST_CASE("flac tag plan: a new run without a block is not written, with an info (N2)", "[flac-tag-plan][picture]") {
    const Flac f(flac_stream({comment("a"), fb::padding(100)}));
    for (const bool withdrawn : {false, true}) {
        INFO(withdrawn);
        TagEdits e;
        e.add_new(kNewTag, TagType::FlacPictures);
        if (withdrawn) e.of(kNewTag).changes.emplace_back(withdrawn_add());
        const WritePlan p = plan_of(f, e);
        CHECK(has(p.infos, "the new run of PICTURE blocks holds no block: it was not written"));
        CHECK(count_kind(p, StepKind::Emit) == 0);
        CHECK(count_kind(p, StepKind::Removed) == 0);
        CHECK(applied(f, p) == f.bytes());
    }
}

TEST_CASE("flac tag plan: a run whose changes are only withdrawn adds is copied (P20)", "[flac-tag-plan][picture]") {
    const Flac f(pic_vec("pic_add_in_place_input"));
    TagEdits e;
    e.of(runs_of(f)[0]->id).changes.emplace_back(withdrawn_add());
    const WritePlan p = plan_of(f, e, pic_config(AG4_WRITE_IN_PLACE_ONLY, 4096));
    CHECK(p.mode == PlanMode::InPlace);
    CHECK(count_kind(p, StepKind::Emit) == 0);
    CHECK(applied(f, p) == f.bytes());
}

TEST_CASE("flac tag plan: a withdrawn add between live changes is skipped, the rest is the reference's", "[flac-tag-plan][picture]") {
    const Flac f(pic_vec("pic_remove_and_add_input"));
    TagEdits e;
    e.of(runs_of(f)[0]->id).changes.emplace_back(withdrawn_add());
    remove_picture(e, f, 0, 0);
    add_picture(e, runs_of(f)[0]->id, "N1");
    CHECK(applied(f, plan_of(f, e, pic_config(AG4_WRITE_AUTO, 100))) == pic_vec("pic_remove_and_add"));
}

TEST_CASE("flac tag plan: what the API refuses about pictures is an internal error here (P18)", "[flac-tag-plan][picture]") {
    const Flac f(mb::cat({id3v2_tag(1024), flac_stream({comment("a"), picture_block(), fb::padding(100)}), ape_tag("Title", "t"), id3v1_tag()}));
    const uint64_t run = id_of(f, TagType::FlacPictures);
    const auto status = [&](const TagEdits& e) { return status_of([&] { (void)plan_of(f, e); }); };
    SECTION("the planner takes the add into the run") {
        TagEdits e;
        add_picture(e, run, "N1");
        CHECK(status(e) == AG4_OK);
    }
    SECTION("an added picture in the Vorbis comment (O6) and in the ID3v1 tag") {
        for (const TagType type : {TagType::VorbisComment, TagType::Id3v1}) {
            INFO(static_cast<int>(type));
            TagEdits e;
            add_picture(e, id_of(f, type), "N1");
            std::string message;
            CHECK(status_of([&] { (void)plan_of(f, e); }, &message) == AG4_INTERNAL);
            if (type != TagType::VorbisComment) CHECK(message == "a picture cannot be written into this tag");
            TagEdits gone;   // a withdrawn one is no picture
            gone.of(id_of(f, type)).changes.emplace_back(withdrawn_add());
            CHECK(status(gone) == AG4_OK);
        }
    }
    SECTION("an added picture without its image or of a type above 20") {
        for (int k = 0; k < 2; ++k) {
            INFO(k);
            ItemChange c = added(++next_added, "N1");
            if (k == 0) c.bytes.clear();
            if (k == 1) c.picture.type = static_cast<PictureType>(21);
            TagEdits e;
            e.of(run).changes.emplace_back(c);
            CHECK(status(e) == AG4_INTERNAL);
        }
    }
    SECTION("an item change of a run other than a removal and an add, or a removal of no item of the run") {
        for (const ItemOp op : {ItemOp::SetText, ItemOp::SetBytes, ItemOp::AppendText, ItemOp::ReplaceText}) {
            TagEdits e;
            ItemChange c;
            c.op = op;
            c.target = runs_of(f)[0]->items.at(0).id;
            c.text = "x";
            e.of(run).changes.emplace_back(c);
            CHECK(status(e) == AG4_INTERNAL);
        }
        TagEdits e;
        ItemChange c;
        c.op = ItemOp::Remove;
        c.target = f.vorbis_tag()->items.at(0).id;   // an item of another tag
        e.of(run).changes.emplace_back(c);
        CHECK(status(e) == AG4_INTERNAL);
    }
    SECTION("a new run beside a run that stays, two new runs, a change of a new run that is no add") {
        TagEdits beside;
        beside.add_new(kNewTag, TagType::FlacPictures);
        add_picture(beside, kNewTag, "N1");
        CHECK(status(beside) == AG4_INTERNAL);
        const Flac g(flac_stream({comment("a"), fb::padding(100)}));
        TagEdits two;
        two.add_new(kNewTag, TagType::FlacPictures);
        two.add_new(kNewTag + 1, TagType::FlacPictures);
        CHECK(status_of([&] { (void)plan_of(g, two); }) == AG4_INTERNAL);
        TagEdits field;
        field.add_new(kNewTag, TagType::FlacPictures);
        set_field(field, kNewTag, Field::Title, "x");
        CHECK(status_of([&] { (void)plan_of(g, field); }) == AG4_INTERNAL);
    }
}

TEST_CASE("flac tag plan: a change of a damaged run is refused, its removal is not (rule 9)", "[flac-tag-plan][picture]") {
    // the second PICTURE block declares a media type of 255 bytes in a payload of 8: the reader keeps the run with the first picture and marks it damaged
    const Flac f(flac_stream({comment("a"), picture_block(), fb::block(6, from_hex("00000003000000ff")), fb::padding(100)}));
    REQUIRE(runs_of(f).size() == 1);
    REQUIRE(runs_of(f)[0]->damaged);
    TagEdits e;
    remove_picture(e, f, 0, 0);
    CHECK(status_of([&] { (void)plan_of(f, e); }) == AG4_UNSUPPORTED);
    TagEdits whole;
    whole.remove_tag(runs_of(f)[0]->id);
    CHECK(status_of([&] { (void)plan_of(f, whole); }) == AG4_OK);
}
