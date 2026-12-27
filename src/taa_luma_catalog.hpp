// MGPU Bridge - Luma Framework's per-title data, as a runtime table (2026-12-08, batch 3).
//
// WHAT THIS IS. Luma ships 69 per-game modules, each one hand-tuned against one title.
// This header is that sediment, reduced to what a bridge needs: which pass is the one,
// what units its motion vectors are in, where its jitter comes from, and whether the
// depth polarity was ever declared. It sits beside taa_ref_catalog.hpp (the RE Engine
// table): one table per upstream provider, both pure data.
//
// SOURCE AND EVIDENCE (all three generated from one run of 70_tools/extract_luma_catalog.py):
//   50_author_study/TAA/Luma_A2_data_catalog_ZH.md   long form, with statistics
//   50_author_study/TAA/luma_a2_catalog.csv          69 rows x 46 columns, machine readable
//   this file                                        33 rows = the modules that really wire SR
//
// DISCIPLINE (copied from taa_ref_catalog.hpp):
//   `verified` is the only claim that matters. Luma's 69 modules are what LUMA believes,
//   not what we measured. Every row here is verified=false: no title yet has depth AND
//   vectors matching this table AND a generated frame. Sekiro only reached 'the tap found
//   a 3840x2160 fmt=34 two-channel target'; units and direction unverified.
//   See 40_reports/LEDGER_coverage_status_ZH.md and RUN_20261208_sekiro_second_run_ZH.md.
//
// HOW TO USE IT.
//   1. find(name) first. If origin is MVO_GAME_RT or MVO_GAME_ENCODED the title already
//      produces a readable velocity field, and units/sign/direction are a DECLARATION
//      (tier 'declared' - never fed to frame generation on that alone).
//   2. origin MVO_MFG_* (Borderlands 2/TPS, Batman AK) means the field only exists because
//      Luma rewrote the game's shaders. We do not do that, so we must compute it ourselves
//      (PLAN P1 prep CS); those rows describe Luma's field, not one we can obtain.
//   3. hdr / inverted_depth / mvs_jittered are tri-state. TRI_ABSENT means Luma never set
//      it and the struct default applies (hdr=true, inverted_depth=false,
//      mvs_jittered=false, mvs_scale=(1,1)). ABSENT MUST BE MEASURED - treating a default
//      as a measurement is exactly how an unverified per-title setting went wrong before.
//   4. DX11 ONLY. Luma is a DX11 framework; a DX12 title has no row here.

#pragma once

#include <cstdint>
#include <cstring>

namespace mgpu
{
namespace taa
{
namespace luma
{

// What the motion vector values must be multiplied by to reach pixels.
// Sources: STUDY section 5.3 (18 measured titles) plus this table's expression column.
enum mv_units : unsigned
{
    MVU_UNKNOWN = 0,   // Luma did not state it, or only a runtime variable
    MVU_UV,            // multiply by the render extent (UV delta)
    MVU_NDC_HALF,      // multiply by +/-0.5 x render extent (NDC delta)
    MVU_PX,            // multiply by 1 (already pixels)
    MVU_RUNTIME,       // the expression is a runtime variable (scale.x, mv_sign, ...)
};

// The sign of the multiplier. NOT the sign of the motion direction - do not conflate them.
enum mv_sign : unsigned { MVS_UNKNOWN = 0, MVS_PP, MVS_NN, MVS_NP, MVS_PN, MVS_RUNTIME };

// Which way: who minus who. MVD_PREV_MINUS_CUR matches our calibrator convention.
enum mv_dir : unsigned { MVD_UNKNOWN = 0, MVD_PREV_MINUS_CUR, MVD_CUR_MINUS_PREV };

// Where the velocity field comes from. MFG_* means Luma manufactured it.
enum mv_origin : unsigned { MVO_UNKNOWN = 0, MVO_GAME_RT, MVO_GAME_ENCODED, MVO_MFG_BYTECODE, MVO_MFG_CAMERA_CS };

// A settings field: absent (struct default applies, must be measured), false, true, or an expression.
enum tri : unsigned { TRI_ABSENT = 0, TRI_FALSE, TRI_TRUE, TRI_EXPR };

// Where `hash` came from. Luma names its patch files after the ORIGINAL shader's hash
// (core.hpp:248 / :1570-1571), so a patch file name is itself an identification key.
enum hash_src : unsigned { HS_NONE = 0, HS_MAIN, HS_PATCH_FILE };

// Where the sub-pixel jitter comes from: Luma generates Halton, or reads the game's / builds its own table.
enum jit_src : unsigned { JIT_NONE = 0, JIT_HALTON, JIT_GAME_OR_LOCAL };

struct game
{
    const char *name;           // Source\Games\<name>; case-insensitive lookup
    hash_src    hash_from;      // source of `hash`; HS_NONE = no identifiable pass (pass_hint is null)
    const char *hash;           // best-scored pass hash, 8 hex digits without 0x; null = undecidable
    unsigned    hash_count;     // number of candidates in hashes_all
    const char *hashes_all;     // every candidate, ';'-separated (Luma itself tests list membership)
    const char *pass_hint;      // the chosen pass's name (Luma's file/list name - its only built-in semantics)
    unsigned    patch_files;    // .hlsl patches under Shaders\<name>
    mv_units    units;
    mv_sign     sign;
    mv_dir      direction;
    mv_origin   origin;
    tri         hdr;
    tri         inverted_depth;
    tri         mvs_jittered;
    const char *mv_scale_x;     // Luma's original expression (evidence, not interpreted); null = unset
    const char *mv_scale_y;
    jit_src     jitter;
    const char *ps_slots;       // PS SRV slots main.cpp reads ('0;4;16'); null = none
    const char *evidence;       // STUDY5.3 / patchfile / expr / unknown
    bool        verified;       // measured here; all false in this file (see the header comment)
};

inline const game kGames[] = {
    // name, hash_from, hash, hash_count, hashes_all, pass_hint, patches, units, sign, dir, origin, hdr, inv, mvj, scale_x, scale_y, jitter, ps_slots, evidence, verified
    { "Batman Arkham Knight", HS_PATCH_FILE, "47811EB4", 9, "067FF80F;2F55F98E;42C0137E;44283FF8;47811EB4;B2A276FD;F98BC308;2CCEAEA7;B42A7F40", "CameraVelocity_0x47811EB4.cs_5_0", 10, MVU_UV, MVS_PP, MVD_PREV_MINUS_CUR, MVO_MFG_CAMERA_CS, TRI_TRUE, TRI_ABSENT, TRI_EXPR, "device_data.render_resolution.x", "device_data.render_resolution.y", JIT_HALTON, "1", "STUDY5.3", false },
    { "Blue Reflection Second Light", HS_MAIN, "27EA459B", 18, "0356F78E;038CC484;04A1EA4C;0651FD77;08CD7E15;0F539095;14785515;27EA459B;29315B88;4763D376;5182EC11;70F00C4A;987DC89C;A13896DC;C95E9F2D;E05124D1;EDDCA1AE;FB128186", "motion_blur", 8, MVU_UV, MVS_NN, MVD_UNKNOWN, MVO_GAME_RT, TRI_TRUE, TRI_FALSE, TRI_FALSE, "-static_cast<float>(width)", "-static_cast<float>(height)", JIT_HALTON, "0;1", "STUDY5.3", false },
    { "Borderlands 2 and The Pre-Sequel", HS_NONE, nullptr, 8, "2079F1E8;7EBF990A;AE61FB46;C84956AA;D00AA2A7;E41621CF;F14F8664;FCFE623E", nullptr, 16, MVU_UV, MVS_PP, MVD_PREV_MINUS_CUR, MVO_MFG_BYTECODE, TRI_ABSENT, TRI_ABSENT, TRI_ABSENT, nullptr, nullptr, JIT_HALTON, "0", "STUDY5.3", false },
    { "Borderlands GOTY Enhanced", HS_NONE, nullptr, 4, "010371F2;0E97A4A0;B030BAA6;FE88487E", nullptr, 18, MVU_UV, MVS_PP, MVD_PREV_MINUS_CUR, MVO_MFG_BYTECODE, TRI_TRUE, TRI_FALSE, TRI_FALSE, "float(scene_desc.Width)", "float(scene_desc.Height)", JIT_HALTON, "0;3", "STUDY5.3", false },
    { "Call of Duty Black Ops 3", HS_PATCH_FILE, "D9288CF8", 46, "14F64B50;15FF4E6D;1744B1D4;224A8BF5;3B3C41EF;3D461B1A;48AE98F9;59F328E3;6240554C;6312E037;6759EF9E;7740A983;8324B585;8FC85155;B037D915;B8A51615;CAF61E7A;CDEFC09A;D9288CF8;DA63105C;DA908072;DFC82E40;0741FB20;0A90E591;24E2A9AA;2807E427;2B62907A;2D7D9715;3E9C52D5;423C810B;4493183C;54AFA103;57CF6767;695A3721;6A8BE686;88BFC754;8F563B81;9AF0BA45;C2E512D7;C4A6CBAF;CF206106;DA2B1386;DD2CD65F;E2EEA441;E...", "aa_t2x_0xD9288CF8.ps_5_0", 40, MVU_PX, MVS_PP, MVD_UNKNOWN, MVO_GAME_ENCODED, TRI_EXPR, TRI_TRUE, TRI_FALSE, "1", "1", JIT_HALTON, "0;11", "patchfile", false },
    { "Call of Duty DX11", HS_PATCH_FILE, "5ABE0D31", 34, "02A618A0;037AF3C6;06858E94;070DC315;0B19F657;2085E3DE;2A81238E;32A122B5;3392C9D8;37E8C9B9;3EF9D893;44E69BB0;4B5C21A8;4EA14FA3;52C606BB;5ABE0D31;5BD08BA5;69C8D55D;7246C756;796F1ECB;85051478;8DD4C132;A4860451;A6AFB6CC;AE05BB6C;C1ABB7B7;C33F2FB3;C8C49F5D;D2FB79D7;D981F82B;E972EF90;F1659011;F545F4AE;FF474774", "h1_motionvectors_world_0x5ABE0D31.ps_5_0", 50, MVU_RUNTIME, MVS_PP, MVD_UNKNOWN, MVO_UNKNOWN, TRI_EXPR, TRI_TRUE, TRI_EXPR, "scale.x", "scale.y", JIT_HALTON, "1;2;4;7", "expr", false },
    { "Deus Ex Mankind Divided", HS_MAIN, "84EF14ED", 3, "84EF14ED;A6A0E453;E30A40E6", "TAA", 4, MVU_UV, MVS_NN, MVD_UNKNOWN, MVO_GAME_RT, TRI_TRUE, TRI_TRUE, TRI_FALSE, "-device_data.render_resolution.x", "-device_data.render_resolution.y", JIT_GAME_OR_LOCAL, nullptr, "STUDY5.3", false },
    { "Dishonored 2", HS_PATCH_FILE, "9F77B624", 30, "94445D2D;A6F33860;D2F50617;08F8ECFE;1A0CD2AE;28E5E21A;30A77929;38E853C8;42873B15;44836908;4CD2BE39;5502077F;6FE8114D;71DCCA26;8EDF67D9;9F77B624;A9F1F7BB;AB0EAF9D;B2BC447A;B9E43380;BC1D41CE;C97890C8;CC4FB5BF;D34DA30E;E3BB1976;E7F82801;E908E905;EE4A38D2;FA5C8CF3;FD4216EA", "AA_TAA_0x06BBC941_0x9F77B624.cs_5_0", 33, MVU_UV, MVS_NN, MVD_UNKNOWN, MVO_GAME_RT, TRI_TRUE, TRI_TRUE, TRI_FALSE, "-(float)render_width_dlss", "-(float)render_height_dlss", JIT_GAME_OR_LOCAL, "0", "STUDY5.3", false },
    { "Fallout 4", HS_MAIN, "61CC29E6", 9, "0307C239;05868F11;1D1E3148;5D1B5B1A;61CC29E6;67685D89;7E8F370A;9B7CD304;E151AD86", "TAA", 7, MVU_UV, MVS_RUNTIME, MVD_UNKNOWN, MVO_GAME_RT, TRI_FALSE, TRI_FALSE, TRI_FALSE, "device_data.render_resolution.x", "device_data.render_resolution.y", JIT_GAME_OR_LOCAL, "0;2;3;9", "STUDY5.3", false },
    { "Far Cry 5", HS_NONE, nullptr, 0, nullptr, nullptr, 6, MVU_PX, MVS_PP, MVD_PREV_MINUS_CUR, MVO_GAME_ENCODED, TRI_ABSENT, TRI_ABSENT, TRI_ABSENT, nullptr, nullptr, JIT_GAME_OR_LOCAL, "0", "STUDY5.3", false },
    { "Final Fantasy VII Remake", HS_PATCH_FILE, "B0F56393", 12, "04BFE575;2174B927;4D6F937E;543327AC;654F1ACD;883B4D40;A9E72423;B0F56393;B3E3D245;B400FAF6;C5CF313F;EAF15117", "Motion_Blur_PS_0xB0F56393.ps_5_0", 29, MVU_PX, MVS_PP, MVD_UNKNOWN, MVO_UNKNOWN, TRI_TRUE, TRI_TRUE, TRI_FALSE, "1.0f", "1.0f", JIT_GAME_OR_LOCAL, "0", "expr", false },
    { "Final Fantasy XV", HS_NONE, nullptr, 28, "CE19992A;0D1CD1AA;18EF8C72;1B5AC203;2558DE2F;37FAF8C5;4F4B7B50;6150AEF2;635313E0;66EDB0A6;75DFE4B0;868891F5;8D509D86;982A3A44;A50F6901;B6934A17;BBA7FA21;BBC1036C;BD58CD85;C3F4D196;C86DCBDA;D1A76BF2;D1F0305E;D92625B9;DB66D833;DD4C5B74;DF1C6BD2;FF665135", nullptr, 38, MVU_UNKNOWN, MVS_UNKNOWN, MVD_UNKNOWN, MVO_UNKNOWN, TRI_TRUE, TRI_FALSE, TRI_FALSE, nullptr, nullptr, JIT_GAME_OR_LOCAL, "0", "unknown", false },
    { "GreedFall", HS_NONE, nullptr, 0, nullptr, nullptr, 4, MVU_UNKNOWN, MVS_UNKNOWN, MVD_UNKNOWN, MVO_UNKNOWN, TRI_TRUE, TRI_TRUE, TRI_FALSE, nullptr, nullptr, JIT_GAME_OR_LOCAL, "0", "unknown", false },
    { "Just Cause 3", HS_PATCH_FILE, "2E64BBF8", 36, "018C83B7;01F41F2D;0BAC4255;23B61EDE;2E0AC461;3DA3DB98;5040BB59;60EB1F22;71D05CE4;87E0C350;8A824E55;8FE1772E;95A485D4;A1037803;E2313E10;F31D7D22;F7078237;02ED497F;295B779F;2B83174E;2E64BBF8;4D2F14D3;75830FB3;7D41B6E9;8339D6AD;85B669F0;8A499F30;93975B54;A2DF6AD4;A6BD80DF;AC126160;B3AB0A4E;C7F0DDA4;CD75CC78;CEF12000;DF7BF9E8", "GenMotionVectors_0x2E64BBF8.vs_5_0", 33, MVU_UV, MVS_NN, MVD_UNKNOWN, MVO_GAME_RT, TRI_TRUE, TRI_TRUE, TRI_FALSE, "-device_data.render_resolution.x", "-device_data.render_resolution.y", JIT_HALTON, "0;1", "STUDY5.3", false },
    { "Kingdom Come Deliverance", HS_PATCH_FILE, "505343B8", 2, "0181192D;505343B8", "SMAA2TX_0x505343B8.ps_5_0", 4, MVU_UV, MVS_PP, MVD_PREV_MINUS_CUR, MVO_GAME_ENCODED, TRI_FALSE, TRI_TRUE, TRI_FALSE, "device_data.render_resolution.x", "device_data.render_resolution.y", JIT_GAME_OR_LOCAL, "16;4", "STUDY5.3", false },
    { "Mafia Definitive Edition", HS_NONE, nullptr, 0, nullptr, nullptr, 4, MVU_UV, MVS_RUNTIME, MVD_PREV_MINUS_CUR, MVO_GAME_RT, TRI_EXPR, TRI_EXPR, TRI_EXPR, "(game_device_data.sr_mv_scale_by_resolution ? device_data.render_resolution.x : 1.f) * mv_sign", "(game_device_data.sr_mv_scale_by_resolution ? device_data.render_resolution.y : 1.f) * mv_sign", JIT_GAME_OR_LOCAL, "0", "STUDY5.3", false },
    { "Mafia III", HS_PATCH_FILE, "2E9DF0A7", 32, "1CFE61B4;2200CBD7;287063DE;2C052C85;2E9DF0A7;3117C877;40AA40D2;4A74FD61;6B4B9B6D;6BC66DF6;6C3629F1;8F956D4C;A8D4D208;AAD0D0DF;AB058843;AC56CA1A;B34DCED1;B6F720AE;B9AC98D5;BC0AAC29;BFC6242E;C778EC2C;D14619D7;D34B2688;D3E6F9E3;D4433701;D77E0B83;DA76D42E;E3CE19B0;E781A41B;F4D0E9C2;FD1D320F", "DownscaleMotionVectors_0x2E9DF0A7.ps_5_0", 36, MVU_UV, MVS_PP, MVD_UNKNOWN, MVO_GAME_RT, TRI_TRUE, TRI_TRUE, TRI_TRUE, "device_data.render_resolution.x", "device_data.render_resolution.y", JIT_HALTON, "0;4;9", "STUDY5.3", false },
    { "Mass Effect Andromeda", HS_MAIN, "D7E13B2A", 49, "04678ABA;05953C5C;0C6BB88C;0FEEC7CA;13AD94B8;18AC2B1A;18F31608;19BB0BE5;212369F4;23293C1D;298A15CE;2EF4225E;312C9FC2;339025EE;376C116B;42871661;44AF10E2;45A42EF5;48148C49;4E197292;5DADB8F2;6071CFCE;62D3752D;66BE1F36;69A9A8E5;71562FF9;71677DB7;75D88114;77867D5B;7DF2AAD4;7E05C06D;812EA2D8;85A01ECD;91B007B8;967D9C96;9D5D747F;A42A680A;B5AEF3E2;B6A91712;B73F1E71;BF21B4E5;C3C08F2B;CE52ACCB;D7E13B2A;E...", "taa_resolve", 15, MVU_NDC_HALF, MVS_NN, MVD_UNKNOWN, MVO_GAME_RT, TRI_ABSENT, TRI_ABSENT, TRI_ABSENT, nullptr, nullptr, JIT_HALTON, "0;9", "STUDY5.3", false },
    { "Metal Gear Solid V The Phantom Pain", HS_NONE, nullptr, 0, nullptr, nullptr, 3, MVU_PX, MVS_RUNTIME, MVD_CUR_MINUS_PREV, MVO_GAME_RT, TRI_FALSE, TRI_TRUE, TRI_FALSE, "motion_vectors_scale_x", "motion_vectors_scale_y", JIT_HALTON, "0;2", "STUDY5.3", false },
    { "Metaphor ReFantazio", HS_NONE, nullptr, 91, "0457B469;0626E62A;06974A0D;0D23069A;10401BC4;13CA235D;155F917A;19F7088B;1A870BC3;29F2DD5F;32EA4F16;3BEAEE64;40C3609D;42C641AC;43A6029F;4444523E;4556846C;4570848A;4738BD67;48B83083;4BA795B0;4F8411AC;5263AEB4;59100809;596A7EF4;5AF9F60E;5BD11C4A;60258879;66D1D047;698E18C4;6B4BFF34;74C65285;74CE22E3;791D21BB;8074A956;83245268;83600C7A;8E41F8DB;8FC43E56;90D867D7;942BB234;A74FE1E5;A7A61EEF;A98201C3;A...", nullptr, 106, MVU_UNKNOWN, MVS_UNKNOWN, MVD_UNKNOWN, MVO_UNKNOWN, TRI_TRUE, TRI_FALSE, TRI_FALSE, nullptr, nullptr, JIT_HALTON, "0;1;2", "unknown", false },
    { "Middle-earth Shadow of War", HS_MAIN, "A4592384", 26, "09C22C0E;0E095BB1;68EABB8D;75F11673;8D06D556;A4592384;F4316866;FD32C367;23FDC1DE;32AD961A;4A2FFA30;708498E1;784E89AD;922EBCCE;9DE77962;9E6060A0;A35C971A;B2EAAA62;BEF04EDB;C033CA59;C2665219;DD3A25B7;EC01FC57;FAF088FD;FC3E803B;FEB3373E", "TAA", 26, MVU_UV, MVS_NN, MVD_UNKNOWN, MVO_GAME_RT, TRI_TRUE, TRI_TRUE, TRI_FALSE, "-device_data.render_resolution.x", "-device_data.render_resolution.y", JIT_GAME_OR_LOCAL, "0", "STUDY5.3", false },
    { "Monster Hunter World", HS_MAIN, "D84C4AF0", 8, "77963D88;BA76C0BA;BCA17DC2;C1DD61BF;D84C4AF0;EF5ED883;F45A211E;9F9DDC10", "TAA", 6, MVU_NDC_HALF, MVS_NP, MVD_UNKNOWN, MVO_GAME_RT, TRI_TRUE, TRI_TRUE, TRI_FALSE, "device_data.render_resolution.x * -0.5", "device_data.render_resolution.y * 0.5", JIT_GAME_OR_LOCAL, "0;1", "STUDY5.3", false },
    { "Mortal Kombat 11", HS_MAIN, "F529F5BE", 3, "A5BFCBC9;ABAF5929;F529F5BE", "TAA", 3, MVU_UV, MVS_NN, MVD_UNKNOWN, MVO_GAME_RT, TRI_TRUE, TRI_TRUE, TRI_FALSE, "-device_data.render_resolution.x", "-device_data.render_resolution.y", JIT_GAME_OR_LOCAL, nullptr, "STUDY5.3", false },
    { "NieR Replicant", HS_MAIN, "AF46DA8B", 19, "253152FD;3DD2E82C;4BA20BF0;64A0A452;744152FF;7B9E33BA;89D61155;AF46DA8B;B2EA4C80;CAA93520;FD188ABA;337BE35A;3958A411;4F1FCF77;79DDC747;840678C8;C5FD8B57;DE89222A;F45B4A15", "taa", 14, MVU_UNKNOWN, MVS_UNKNOWN, MVD_UNKNOWN, MVO_UNKNOWN, TRI_TRUE, TRI_FALSE, TRI_FALSE, nullptr, nullptr, JIT_HALTON, "0", "unknown", false },
    { "Persona 5 Royal", HS_NONE, nullptr, 1, "0D85D1F6", nullptr, 8, MVU_UNKNOWN, MVS_UNKNOWN, MVD_UNKNOWN, MVO_UNKNOWN, TRI_TRUE, TRI_FALSE, TRI_FALSE, nullptr, nullptr, JIT_HALTON, "0", "unknown", false },
    { "Prey", HS_PATCH_FILE, "D8072D98", 139, "047AB485;04F3917C;09633436;0985E036;0EECCD39;1023CD1B;12FCB47B;137508A0;13931B36;17272B5B;18F8FE13;190C1E5F;1F112E23;218AB78E;244FADF6;246F473B;257C0A5E;26EC4EEF;2ACD9140;2B2C1F49;2C8E3DB5;2DD31335;2E9A5D4C;327F97C8;328A47A2;34EC0165;37ACE8EF;387DF740;399ABE65;3AB08F91;3AD18D25;3C6365F6;3C79EAB8;3C837A43;3C927D5E;3CB0390B;3F1B1C30;4435D741;446A3AC5;47B723BD;49069F56;496492FE;4BF252F6;4FB93E44;5...", "PostAA_AA_FXAA_0xD8072D98.ps_5_0", 156, MVU_UV, MVS_PP, MVD_UNKNOWN, MVO_GAME_RT, TRI_EXPR, TRI_TRUE, TRI_TRUE, "static_cast<float>(dlss_render_resolution[0])", "static_cast<float>(dlss_render_resolution[1])", JIT_HALTON, "0;1", "STUDY5.3", false },
    { "Saints Row The Third Remastered", HS_NONE, nullptr, 5, "835784B0;DC53984F;DCA5C823;E85564EB;FEDD50B7", nullptr, 17, MVU_PX, MVS_RUNTIME, MVD_PREV_MINUS_CUR, MVO_GAME_ENCODED, TRI_TRUE, TRI_ABSENT, TRI_EXPR, nullptr, nullptr, JIT_HALTON, "0", "STUDY5.3", false },
    { "Sekiro", HS_NONE, nullptr, 6, "49231113;775D9A9E;C0C87BF5;CC15C41B;DB1689BD;F38F291F", nullptr, 9, MVU_UNKNOWN, MVS_UNKNOWN, MVD_UNKNOWN, MVO_UNKNOWN, TRI_ABSENT, TRI_ABSENT, TRI_ABSENT, nullptr, nullptr, JIT_GAME_OR_LOCAL, "0;2;3", "unknown", false },
    { "Snowbreak Containment Zone", HS_NONE, nullptr, 0, nullptr, nullptr, 5, MVU_UV, MVS_RUNTIME, MVD_UNKNOWN, MVO_GAME_RT, TRI_TRUE, TRI_TRUE, TRI_FALSE, "sr_mvs_x_scale", "sr_mvs_y_scale", JIT_GAME_OR_LOCAL, "0", "STUDY5.3", false },
    { "Sunset Overdrive", HS_PATCH_FILE, "524BC7C4", 10, "0FA626B3;11DDCB3A;7880CCF1;80649033;92D51420;524BC7C4;928DFB65;B2BBC089;EE7FB6CC;F7085ACD", "LinearDepthCameraVelocity_0x524BC7C4.ps_5_0", 21, MVU_UNKNOWN, MVS_UNKNOWN, MVD_UNKNOWN, MVO_UNKNOWN, TRI_ABSENT, TRI_ABSENT, TRI_ABSENT, nullptr, nullptr, JIT_HALTON, "0;3;5;6;7", "unknown", false },
    { "The Evil Within 2", HS_MAIN, "B57DD4D6", 1, "B57DD4D6", "TAA", 4, MVU_UV, MVS_NN, MVD_UNKNOWN, MVO_GAME_RT, TRI_TRUE, TRI_FALSE, TRI_FALSE, "device_data.render_resolution.x * -1.0f", "device_data.render_resolution.y * -1.0f", JIT_GAME_OR_LOCAL, "0", "STUDY5.3", false },
    { "Unreal Engine", HS_NONE, nullptr, 18, "0E11A2AB;25C6717E;4E6F963D;557A2773;5D8168DF;67F5B2A7;731F0609;7C1D6772;8D5C5C52;9F7FC5A3;C3126A03;C89B89AF;CB51E127;CE105961;D31115EE;DCFDF14D;E45B4EB7;F207E935", nullptr, 23, MVU_PX, MVS_PP, MVD_PREV_MINUS_CUR, MVO_GAME_ENCODED, TRI_TRUE, TRI_TRUE, TRI_FALSE, "1.0f", "1.0f", JIT_GAME_OR_LOCAL, "0", "STUDY5.3", false },
    { "Watch Dogs 2", HS_PATCH_FILE, "E82D1C86", 28, "1445F2D0;14AA8AC5;26F06565;29C5D2F6;39F7EEDF;4053E8B2;45FD59AC;99D12381;A16E9FBD;AC50585B;C8873B8F;D298ACCF;DA6D8AA0;E82D1C86;EED9A3FF;35B62AAF;50FCE30F;5554278D;570E07E7;5E003A74;6C8FE673;81F526F9;84DB2096;9FBB1F7F;A24A330C;C43EE4EC;D3658A8E;E1396EE9", "SMAA_0xE82D1C86.ps_5_0", 23, MVU_UV, MVS_NN, MVD_UNKNOWN, MVO_GAME_RT, TRI_TRUE, TRI_TRUE, TRI_FALSE, "-g_perFrame.RenderResolution.x", "-g_perFrame.RenderResolution.y", JIT_HALTON, nullptr, "STUDY5.3", false },
};

static constexpr unsigned kGameCount = sizeof(kGames) / sizeof(kGames[0]);

inline const game *find(const char *name)
{
    if (name == nullptr) return nullptr;
    for (const game &g : kGames)
        if (_stricmp(g.name, name) == 0) return &g;
    return nullptr;
}

}   // namespace luma
}   // namespace taa
}   // namespace mgpu
