// MGPU Bridge - the CAPTURE PROFILE: per-title WHAT to take and HOW to read it.
//
// GENERATED FILE (70_tools/gen_capture_profile.ps1) - edit the generator, not this file.
//
// SOURCE OF EVERY ROW BELOW: Luma framework A2 catalog (50_author_study/TAA/luma_a2_catalog.csv,
// 69 modules x 46 columns) restricted to sr_wired=1 (33 titles), plus the shader folder for the
// motion-vector writer hash (Luma names a patch after the ORIGINAL shader hash, so the file name
// motionvectors_0x<HASH>.ps_5_0.hlsl IS the identification key of the pass that writes the field).
//
// DISCIPLINE. Luma's numbers are what LUMA believes, not what we measured: every generated row
// says UNVERIFIED and carries the catalog's own semantic_source. A row is a DECLARATION to be
// tested, never a measurement. The one measured row (Sekiro) is marked as such and keeps its own
// evidence string.
//
// MATCHING. `exe` is filled only where Luma's own module source names the executable (or our own
// runs did). Elsewhere it is nullptr and `title` is the fallback key: guessing an exe name would be
// exactly the kind of invented fact this table exists to avoid.
#pragma once

namespace mgpu::caprofile
{
struct title
{
    const char *exe;            // lower-case exe name, or nullptr when no source names it
    const char *title;          // Luma's module name (fallback match key)
    const char *api;            // "dx11" (Luma is a DX11 framework)
    unsigned    mvec_fmt;       // DXGI_FORMAT of the velocity target, 0 = any/unknown
    unsigned    mvec_w, mvec_h; // expected extent, 0 = any/unknown
    const char *units;          // "uv" | "uvhalf" | "px" | "" (unknown)
    int         sign_x, sign_y; // multiplier sign the scale carries
    unsigned    depth_inverted; // 1 = the title's depth is inverted
    unsigned    depth_known;    // 1 = Luma stated the polarity, 0 = absent/expression
    unsigned    flags;          // bit0 = mv_low_res, bit1 = mv_jittered
    unsigned    verified;       // 1 = MEASURED on this rig, 0 = Luma's declaration (may fill a gap, never override an ini)
    unsigned    mv_hash;        // the shader that WRITES the field (Luma patch-file name), 0 = unknown
    unsigned    pass_hash;      // Luma's SR anchor pass (primary_hash), 0 = none
    const char *hashes_all;     // semicolon-separated candidate hashes (Luma's whole list for the title)
    const char *depth_src;
    const char *camera;
    const char *evidence;
};

inline const title kTitles[] =
{
    // ---- sekiro.exe: MEASURED on this rig (not Luma data) ----
    { "sekiro.exe", "Sekiro", "dx11", 34u, 3840u, 2160u, "uvhalf", -1, -1, 1u, 1u,
      0u, 1u, 0u, 0u, nullptr,
      "ReShade depth tap (mgpu_depth_tap.fx -> MGPU_DepthOutTex)",
      "cb#0 240 B, projection at row 7",
      "measured 2026-12-08 / 2026-12-11 on this rig - RUN_20261211_1915 sections 2-5 and 15" },
    { nullptr, "Batman Arkham Knight", "dx11", 0u, 0u, 0u, "uv", 1, 1, 0u, 0u, 0u, 0u, 0u, 1199644340u, "067FF80F;2F55F98E;42C0137E;44283FF8;47811EB4;B2A276FD;F98BC308;2CCEAEA7;B42A7F40", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { "blue reflection second light.exe", "Blue Reflection Second Light", "dx11", 0u, 0u, 0u, "uv", -1, -1, 0u, 1u, 0u, 0u, 0u, 669664667u, "0356F78E;038CC484;04A1EA4C;0651FD77;08CD7E15;0F539095;14785515;27EA459B;29315B88;4763D376;5182EC11;70F00C4A;987DC89C;A13896DC;C95E9F2D;E05124D1;EDDCA1AE;FB128186", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Borderlands 2 and The Pre-Sequel", "dx11", 0u, 0u, 0u, "uv", 1, 1, 0u, 0u, 0u, 0u, 0u, 0u, "2079F1E8;7EBF990A;AE61FB46;C84956AA;D00AA2A7;E41621CF;F14F8664;FCFE623E", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Borderlands GOTY Enhanced", "dx11", 0u, 0u, 0u, "uv", 1, 1, 0u, 1u, 0u, 0u, 0u, 0u, "010371F2;0E97A4A0;B030BAA6;FE88487E", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { "blackops3.exe", "Call of Duty Black Ops 3", "dx11", 0u, 0u, 0u, "px", 1, 1, 1u, 1u, 0u, 0u, 3097826837u, 3643313400u, "14F64B50;15FF4E6D;1744B1D4;224A8BF5;3B3C41EF;3D461B1A;48AE98F9;59F328E3;6240554C;6312E037;6759EF9E;7740A983;8324B585;8FC85155;B037D915;B8A51615;CAF61E7A;CDEFC09A;D9288CF8;DA63105C;DA908072;DFC82E40;0741FB20;0A90E591;24E2A9AA;2807E427;2B62907A;2D7D9715;3E9C52D5;423C810B;4493183C;54AFA103;57CF6767;695A3721;6A8BE686;88BFC754;8F563B81;9AF0BA45;C2E512D7;C4A6CBAF;CF206106;DA2B1386;DD2CD65F;E2EEA441;E6F1994E;F0897820", "", "", "Luma A2 catalog, semantic=patchfile, UNVERIFIED" },
    { nullptr, "Call of Duty DX11", "dx11", 0u, 0u, 0u, "", 1, 1, 1u, 1u, 0u, 0u, 1522404657u, 1522404657u, "02A618A0;037AF3C6;06858E94;070DC315;0B19F657;2085E3DE;2A81238E;32A122B5;3392C9D8;37E8C9B9;3EF9D893;44E69BB0;4B5C21A8;4EA14FA3;52C606BB;5ABE0D31;5BD08BA5;69C8D55D;7246C756;796F1ECB;85051478;8DD4C132;A4860451;A6AFB6CC;AE05BB6C;C1ABB7B7;C33F2FB3;C8C49F5D;D2FB79D7;D981F82B;E972EF90;F1659011;F545F4AE;FF474774", "", "", "Luma A2 catalog, semantic=expr, UNVERIFIED" },
    { nullptr, "Deus Ex Mankind Divided", "dx11", 0u, 0u, 0u, "uv", -1, -1, 1u, 1u, 0u, 0u, 0u, 2230260973u, "84EF14ED;A6A0E453;E30A40E6", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Dishonored 2", "dx11", 0u, 0u, 0u, "uv", -1, -1, 1u, 1u, 0u, 0u, 0u, 2675422756u, "94445D2D;A6F33860;D2F50617;08F8ECFE;1A0CD2AE;28E5E21A;30A77929;38E853C8;42873B15;44836908;4CD2BE39;5502077F;6FE8114D;71DCCA26;8EDF67D9;9F77B624;A9F1F7BB;AB0EAF9D;B2BC447A;B9E43380;BC1D41CE;C97890C8;CC4FB5BF;D34DA30E;E3BB1976;E7F82801;E908E905;EE4A38D2;FA5C8CF3;FD4216EA", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Fallout 4", "dx11", 0u, 0u, 0u, "uv", 1, 1, 0u, 1u, 0u, 0u, 0u, 1640770022u, "0307C239;05868F11;1D1E3148;5D1B5B1A;61CC29E6;67685D89;7E8F370A;9B7CD304;E151AD86", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Far Cry 5", "dx11", 0u, 0u, 0u, "px", 1, 1, 0u, 0u, 0u, 0u, 0u, 0u, nullptr, "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Final Fantasy VII Remake", "dx11", 0u, 0u, 0u, "px", 1, 1, 1u, 1u, 0u, 0u, 0u, 2968871827u, "04BFE575;2174B927;4D6F937E;543327AC;654F1ACD;883B4D40;A9E72423;B0F56393;B3E3D245;B400FAF6;C5CF313F;EAF15117", "", "", "Luma A2 catalog, semantic=expr, UNVERIFIED" },
    { nullptr, "Final Fantasy XV", "dx11", 0u, 0u, 0u, "", 1, 1, 0u, 1u, 0u, 0u, 0u, 0u, "CE19992A;0D1CD1AA;18EF8C72;1B5AC203;2558DE2F;37FAF8C5;4F4B7B50;6150AEF2;635313E0;66EDB0A6;75DFE4B0;868891F5;8D509D86;982A3A44;A50F6901;B6934A17;BBA7FA21;BBC1036C;BD58CD85;C3F4D196;C86DCBDA;D1A76BF2;D1F0305E;D92625B9;DB66D833;DD4C5B74;DF1C6BD2;FF665135", "", "", "Luma A2 catalog, semantic=unknown, UNVERIFIED" },
    { nullptr, "GreedFall", "dx11", 0u, 0u, 0u, "", 1, 1, 1u, 1u, 0u, 0u, 0u, 0u, nullptr, "", "", "Luma A2 catalog, semantic=unknown, UNVERIFIED" },
    { nullptr, "Just Cause 3", "dx11", 0u, 0u, 0u, "uv", -1, -1, 1u, 1u, 0u, 0u, 778353656u, 778353656u, "018C83B7;01F41F2D;0BAC4255;23B61EDE;2E0AC461;3DA3DB98;5040BB59;60EB1F22;71D05CE4;87E0C350;8A824E55;8FE1772E;95A485D4;A1037803;E2313E10;F31D7D22;F7078237;02ED497F;295B779F;2B83174E;2E64BBF8;4D2F14D3;75830FB3;7D41B6E9;8339D6AD;85B669F0;8A499F30;93975B54;A2DF6AD4;A6BD80DF;AC126160;B3AB0A4E;C7F0DDA4;CD75CC78;CEF12000;DF7BF9E8", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Kingdom Come Deliverance", "dx11", 0u, 0u, 0u, "uv", 1, 1, 1u, 1u, 0u, 0u, 0u, 1347634104u, "0181192D;505343B8", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Mafia Definitive Edition", "dx11", 0u, 0u, 0u, "uv", 1, 1, 0u, 0u, 0u, 0u, 0u, 0u, nullptr, "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Mafia III", "dx11", 0u, 0u, 0u, "uv", 1, 1, 1u, 1u, 2u, 0u, 782102695u, 782102695u, "1CFE61B4;2200CBD7;287063DE;2C052C85;2E9DF0A7;3117C877;40AA40D2;4A74FD61;6B4B9B6D;6BC66DF6;6C3629F1;8F956D4C;A8D4D208;AAD0D0DF;AB058843;AC56CA1A;B34DCED1;B6F720AE;B9AC98D5;BC0AAC29;BFC6242E;C778EC2C;D14619D7;D34B2688;D3E6F9E3;D4433701;D77E0B83;DA76D42E;E3CE19B0;E781A41B;F4D0E9C2;FD1D320F", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Mass Effect Andromeda", "dx11", 0u, 0u, 0u, "uvhalf", -1, -1, 0u, 0u, 0u, 0u, 0u, 3621862186u, "04678ABA;05953C5C;0C6BB88C;0FEEC7CA;13AD94B8;18AC2B1A;18F31608;19BB0BE5;212369F4;23293C1D;298A15CE;2EF4225E;312C9FC2;339025EE;376C116B;42871661;44AF10E2;45A42EF5;48148C49;4E197292;5DADB8F2;6071CFCE;62D3752D;66BE1F36;69A9A8E5;71562FF9;71677DB7;75D88114;77867D5B;7DF2AAD4;7E05C06D;812EA2D8;85A01ECD;91B007B8;967D9C96;9D5D747F;A42A680A;B5AEF3E2;B6A91712;B73F1E71;BF21B4E5;C3C08F2B;CE52ACCB;D7E13B2A;E3D57A10;EB91AB31;F502F7C9;F764A98B;F8A12BF4", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Metal Gear Solid V The Phantom Pain", "dx11", 0u, 0u, 0u, "px", 1, 1, 1u, 1u, 0u, 0u, 0u, 0u, nullptr, "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Metaphor ReFantazio", "dx11", 0u, 0u, 0u, "", 1, 1, 0u, 1u, 0u, 0u, 0u, 0u, "0457B469;0626E62A;06974A0D;0D23069A;10401BC4;13CA235D;155F917A;19F7088B;1A870BC3;29F2DD5F;32EA4F16;3BEAEE64;40C3609D;42C641AC;43A6029F;4444523E;4556846C;4570848A;4738BD67;48B83083;4BA795B0;4F8411AC;5263AEB4;59100809;596A7EF4;5AF9F60E;5BD11C4A;60258879;66D1D047;698E18C4;6B4BFF34;74C65285;74CE22E3;791D21BB;8074A956;83245268;83600C7A;8E41F8DB;8FC43E56;90D867D7;942BB234;A74FE1E5;A7A61EEF;A98201C3;AA5FA872;AC0C30DA;AC5361B3;B2510239;B60A4BD4;B8A229B4;BC1CB334;BC35C89E;BF5FF106;CA9890B9;CC0E1722;D24AA7C9;D4E02B75;E30ADBA6;E52D3977;E74080FF;EA628D0C;EAC4051F;EF234E0D;F02623E0;F1C91A88;F428E7C9;F48CCAC1;F9DBB0A3;FD1E6280;0588D60D;0AA797C9;1211EC61;14BF2C48;177304E4;1A75C9AE;1F993880;3635CFDE;4635A537;59F6C52E;99537E25;9D742F00;A7108284;AC103037;B6DF47F2;B8FC831F;C1787BC6;D3D5EE6D;D8196629;E467A708;E7F75BFE;FCD6C791", "", "", "Luma A2 catalog, semantic=unknown, UNVERIFIED" },
    { nullptr, "Middle-earth Shadow of War", "dx11", 0u, 0u, 0u, "uv", -1, -1, 1u, 1u, 0u, 0u, 0u, 2757305220u, "09C22C0E;0E095BB1;68EABB8D;75F11673;8D06D556;A4592384;F4316866;FD32C367;23FDC1DE;32AD961A;4A2FFA30;708498E1;784E89AD;922EBCCE;9DE77962;9E6060A0;A35C971A;B2EAAA62;BEF04EDB;C033CA59;C2665219;DD3A25B7;EC01FC57;FAF088FD;FC3E803B;FEB3373E", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Monster Hunter World", "dx11", 0u, 0u, 0u, "uvhalf", -1, 1, 1u, 1u, 0u, 0u, 0u, 3628878576u, "77963D88;BA76C0BA;BCA17DC2;C1DD61BF;D84C4AF0;EF5ED883;F45A211E;9F9DDC10", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Mortal Kombat 11", "dx11", 0u, 0u, 0u, "uv", -1, -1, 1u, 1u, 0u, 0u, 0u, 4113167806u, "A5BFCBC9;ABAF5929;F529F5BE", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "NieR Replicant", "dx11", 0u, 0u, 0u, "", 1, 1, 0u, 1u, 0u, 0u, 0u, 2940656267u, "253152FD;3DD2E82C;4BA20BF0;64A0A452;744152FF;7B9E33BA;89D61155;AF46DA8B;B2EA4C80;CAA93520;FD188ABA;337BE35A;3958A411;4F1FCF77;79DDC747;840678C8;C5FD8B57;DE89222A;F45B4A15", "", "", "Luma A2 catalog, semantic=unknown, UNVERIFIED" },
    { nullptr, "Persona 5 Royal", "dx11", 0u, 0u, 0u, "", 1, 1, 0u, 1u, 0u, 0u, 0u, 0u, "0D85D1F6", "", "", "Luma A2 catalog, semantic=unknown, UNVERIFIED" },
    { nullptr, "Prey", "dx11", 0u, 0u, 0u, "uv", 1, 1, 1u, 1u, 2u, 0u, 0u, 3624349080u, "047AB485;04F3917C;09633436;0985E036;0EECCD39;1023CD1B;12FCB47B;137508A0;13931B36;17272B5B;18F8FE13;190C1E5F;1F112E23;218AB78E;244FADF6;246F473B;257C0A5E;26EC4EEF;2ACD9140;2B2C1F49;2C8E3DB5;2DD31335;2E9A5D4C;327F97C8;328A47A2;34EC0165;37ACE8EF;387DF740;399ABE65;3AB08F91;3AD18D25;3C6365F6;3C79EAB8;3C837A43;3C927D5E;3CB0390B;3F1B1C30;4435D741;446A3AC5;47B723BD;49069F56;496492FE;4BF252F6;4FB93E44;51F2811A;53529823;5636A813;56EB7254;57B2FF36;5BA67B70;5CB74382;5CEEE686;5D7B9189;5E44BBBE;62E6A660;6443F246;6502E54B;65DB239B;66FD11D0;6AFB4B4E;6DEA1BE4;762BCB93;785D77E9;79890C7E;7CB6D4E5;7D24CCF0;7E78A085;81CE942F;83557B79;8395DEE7;83AE9250;843C05B1;8530FBB2;86495915;86B14F15;8902E4CF;8B135192;8C1CA0AD;8ED16436;92846B23;931C3D9A;9391298E;94C3A664;95B73ADE;971A2F31;98496448;994768B0;9965BDA8;9AFCED9B;9B2630A0;9D7A97B8;9EE768AF;A3EFAE06;A5141472;A7CE26CD;ACF7F52E;AED014D7;B01E0A76;B5B1C854;B5DC761A;B969DC27;BC701A4E;BF813081;BFC44469;C2F1D3F6;C48F8D96;C54F3986;C677AADC;CBC8C051;CEAAD252;D0C2257A;D3F329AC;D8072D98;DA03C3A0;DAA20F29;DB7C2F45;DB98D83F;DD6AB128;DDDE2220;DF9981C9;DF9D2265;DFCCBEF3;E2E8CDE7;E6A12A63;E6F11DCC;E9D92B11;EAA8699D;ECF776BD;ED01E418;ED6287FE;F190287F;F355426A;F3AF32D8;F4E69E2D;F87B4963;F886A441;F890EA7D;FAEE5EE9;FDE17EBD", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Saints Row The Third Remastered", "dx11", 0u, 0u, 0u, "px", 1, 1, 0u, 0u, 0u, 0u, 0u, 0u, "835784B0;DC53984F;DCA5C823;E85564EB;FEDD50B7", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Snowbreak Containment Zone", "dx11", 0u, 0u, 0u, "uv", 1, 1, 1u, 1u, 0u, 0u, 0u, 0u, nullptr, "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { "sunset.exe", "Sunset Overdrive", "dx11", 0u, 0u, 0u, "", 1, 1, 0u, 0u, 0u, 0u, 0u, 1380698052u, "0FA626B3;11DDCB3A;7880CCF1;80649033;92D51420;524BC7C4;928DFB65;B2BBC089;EE7FB6CC;F7085ACD", "", "", "Luma A2 catalog, semantic=unknown, UNVERIFIED" },
    { nullptr, "The Evil Within 2", "dx11", 0u, 0u, 0u, "uv", -1, -1, 0u, 1u, 0u, 0u, 0u, 3044922582u, "B57DD4D6", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Unreal Engine", "dx11", 0u, 0u, 0u, "px", 1, 1, 1u, 1u, 0u, 0u, 0u, 0u, "0E11A2AB;25C6717E;4E6F963D;557A2773;5D8168DF;67F5B2A7;731F0609;7C1D6772;8D5C5C52;9F7FC5A3;C3126A03;C89B89AF;CB51E127;CE105961;D31115EE;DCFDF14D;E45B4EB7;F207E935", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
    { nullptr, "Watch Dogs 2", "dx11", 0u, 0u, 0u, "uv", -1, -1, 1u, 1u, 0u, 0u, 0u, 3895270534u, "1445F2D0;14AA8AC5;26F06565;29C5D2F6;39F7EEDF;4053E8B2;45FD59AC;99D12381;A16E9FBD;AC50585B;C8873B8F;D298ACCF;DA6D8AA0;E82D1C86;EED9A3FF;35B62AAF;50FCE30F;5554278D;570E07E7;5E003A74;6C8FE673;81F526F9;84DB2096;9FBB1F7F;A24A330C;C43EE4EC;D3658A8E;E1396EE9", "", "", "Luma A2 catalog, semantic=STUDY5.3, UNVERIFIED" },
};

inline unsigned count() { return (unsigned)(sizeof(kTitles) / sizeof(kTitles[0])); }

// Case-insensitive match on the bare exe name (no path). nullptr = this title has no profile.
inline const title *find(const char *exe_name)
{
    if (exe_name == nullptr || exe_name[0] == 0) return nullptr;
    for (unsigned i = 0; i < count(); ++i)
    {
        const char *a = kTitles[i].exe;
        if (a == nullptr) continue;
        const char *b = exe_name;
        while (*a != 0 && *b != 0)
        {
            char ca = *a, cb = *b;
            if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
            if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
            if (ca != cb) break;
            ++a; ++b;
        }
        if (*a == 0 && *b == 0) return &kTitles[i];
    }
    return nullptr;
}
}
