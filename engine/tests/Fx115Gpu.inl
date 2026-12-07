// Lote 1.1.5 (Fx115.cpp): cada efeito contra a referência medida no After
// Effects. A entrada sai de contas inteiras; a referência são só números em dez
// pontos, cor codificada x 10000. Cada efeito tem dois casos: padrão e todos os
// controles mexidos. Erro impresso em níveis de 0 a 255.
namespace fx115_test {

struct Sample { u16 x, y, r, g, b; };
struct Case { const char* key; u32 frame; const char* params; Sample points[10]; };

const Case kCases[] = {
    {"aurea.color.dog_vision", 0, R"j([])j",
     {{45,147,2784,2784,7843}, {44,67,7569,7569,1568}, {252,155,2117,2117,1568}, {188,132,4412,4412,7843}, {191,110,7353,7353,1568},
      {226,5,7843,7843,7843}, {12,82,7255,7255,7843}, {155,69,2137,2137,7843}, {50,77,7706,7706,7843}, {129,48,4314,4314,7843}}},
    {"aurea.color.vintage_2strip", 0, R"j([])j",
     {{45,147,3233,4204,3825}, {44,67,9572,4238,3856}, {252,155,1838,2144,1951}, {188,132,7546,3471,3158}, {191,110,8911,4396,3999},
      {226,5,7030,8419,7660}, {12,82,7873,7058,6421}, {155,69,3685,3026,2753}, {50,77,8107,7503,6826}, {129,48,1193,7660,6969}}},
    {"aurea.color.vintage_3strip", 0, R"j([])j",
     {{45,147,1902,1304,10000}, {44,67,10000,3406,600}, {188,132,7401,546,8262}, {191,110,10000,4199,678}, {226,5,5998,9705,7612},
      {12,82,7975,5709,7975}, {155,69,2146,258,10000}, {50,77,8242,6695,7715}, {129,48,460,7955,8767}, {174,146,8251,212,7575}}},
    {"aurea.color.zebrafy", 0, R"j([])j",
     {{45,147,9566,9566,9566}, {159,19,9928,9928,9928}, {188,132,92,92,92}, {226,5,3091,3091,3091}, {12,82,21,21,21},
      {155,69,8748,8748,8748}, {50,77,1149,1149,1149}, {25,27,9758,9758,9758}, {173,135,9993,9993,9993}, {239,35,9969,9969,9969}}},
    {"aurea.color.zebrafy_color", 0, R"j([])j",
     {{188,132,9995,29,253}, {309,52,9992,97,7882}, {49,24,9827,323,2045}, {176,24,74,6290,258}, {154,75,9755,5620,519},
      {138,170,52,611,72}, {179,144,9827,119,155}, {230,90,21,576,108}, {208,17,7,9975,176}, {26,93,42,536,479}}},
    {"aurea.stylize.band_pass", 0, R"j([])j",
     {{45,147,3613,0,5271}, {44,67,9988,4351,4525}, {252,155,2225,0,4385}, {159,19,331,3686,4970}, {188,132,7270,0,5364},
      {226,5,4520,10000,8282}, {12,82,5122,6482,6110}, {155,69,4113,0,5434}, {50,77,8119,7578,5374}, {129,48,597,9354,5501}}},
    {"aurea.light.glow_orthicon", 0, R"j([])j",
     {{45,147,3176,1581,7843}, {44,67,9568,5568,443}, {188,132,7121,0,7843}, {191,110,8902,5804,226}, {226,5,6620,8706,7843},
      {12,82,6576,5481,7843}, {155,69,3647,26,7843}, {50,77,7732,6963,7843}, {129,48,619,7569,7843}, {174,146,8078,0,7843}}},
    {"aurea.stylize.edge_colorize", 0, R"j([])j",
     {{45,147,22,19,11}, {44,67,346,322,313}, {252,155,1941,1045,612}, {159,19,399,32,32}, {188,132,571,674,1094},
      {191,110,322,436,899}, {226,5,152,198,426}, {12,82,943,661,387}, {155,69,83,134,342}, {50,77,1276,1091,661}}},
    {"aurea.stylize.edges_in_direction", 0, R"j([])j",
     {{45,147,388,891,0}, {252,155,0,0,0}, {159,19,0,1040,0}, {188,132,388,296,0}, {191,110,388,523,0},
      {226,5,0,1594,0}, {12,82,0,582,0}, {293,150,0,936,0}, {174,146,388,66,0}, {173,135,387,171,4303}}},
    {"aurea.stylize.edge_detect_double", 0, R"j([])j",
     {{45,147,11,1688,930}, {44,67,1301,181,941}, {252,155,368,2895,1655}, {188,132,99,3115,1054}, {191,110,867,496,2077},
      {226,5,188,2276,2125}, {12,82,154,87,831}, {155,69,1,2199,441}, {50,77,304,133,1078}, {129,48,897,430,1502}}},
    {"aurea.distort.flys_eye_rect", 0, R"j([])j",
     {{44,67,9719,5708,7843}, {25,27,4202,648,1568}, {49,24,6242,1355,1568}, {163,27,987,2729,7843}, {176,24,437,3048,1568},
      {29,73,9732,7392,1568}, {50,17,7471,1919,7843}, {71,16,9118,2882,1568}, {58,46,8189,5484,1568}, {111,70,320,5965,1568}}},
    {"aurea.distort.flys_eye_hex", 0, R"j([])j",
     {{45,147,3781,157,7843}, {50,77,7311,7847,7843}, {25,27,4818,819,1568}, {49,24,8323,2358,7843}, {163,27,987,2729,7843},
      {46,30,8558,2750,1568}, {176,24,1904,1834,7843}, {114,39,3226,9755,7843}, {305,17,1380,267,1568}, {90,79,3019,8521,7843}}},
    {"aurea.distort.flys_eye_circles", 0, R"j([])j",
     {{198,94,8692,6394,1568}, {100,163,4621,7058,1568}, {71,16,9379,3231,4706}, {111,70,1627,7785,4706}, {5,14,1712,188,4706},
      {259,95,2229,9121,1568}, {14,73,7261,4897,1568}, {26,120,7248,4594,7843}, {100,30,5784,7146,7843}, {43,24,7444,1910,7843}}},
    {"aurea.distort.kaleido_radial", 0, R"j([])j",
     {{45,147,8569,725,7843}, {159,19,5252,9134,7843}, {44,110,6843,441,7843}, {274,26,7627,314,1568}, {47,33,8255,466,7843},
      {44,153,7863,657,1568}, {27,40,5941,8480,1568}, {179,144,2441,9537,7843}, {285,91,6216,451,1568}, {314,134,216,2000,1568}}},
    {"aurea.distort.stretch_frame_edges", 0, R"j([])j",
     {{45,147,5146,1657,1568}, {44,67,8490,4843,7843}, {188,132,6413,939,7843}, {191,110,7668,3297,7843}, {226,5,9502,2491,1568},
      {12,82,7162,6588,7843}, {155,69,3471,921,7843}, {50,77,9821,6437,1568}, {25,27,3782,824,7843}, {44,110,8138,7706,1568}}},
    {"aurea.distort.warp_waves2", 0, R"j([])j",
     {{44,67,9430,5699,1568}, {159,19,1540,1971,7843}, {226,5,5806,8078,1568}, {12,82,9446,5668,7843}, {44,110,7703,7470,1568},
      {213,15,7967,6613,7843}, {297,25,4582,9726,7843}, {310,127,5939,6909,7843}, {310,174,8648,7211,1568}, {46,30,9436,3064,1568}}},
    {"aurea.distort.warp_puddle", 0, R"j([])j",
     {{12,82,6623,6508,7843}, {50,77,7602,7625,7798}, {213,15,6175,6528,7843}, {163,83,5658,2923,7843}, {100,163,4756,9652,7843},
      {77,97,4791,8054,7843}, {305,17,3904,7653,7843}, {8,111,8720,8068,1568}, {307,94,4779,9400,7843}, {283,130,1315,759,7843}}},
    {"aurea.distort.warp_puff", 0, R"j([])j",
     {{45,147,4640,660,1568}, {44,67,8498,7164,7843}, {159,19,361,5138,1568}, {188,132,8655,3877,7843}, {191,110,9395,6894,1568},
      {226,5,7790,6791,7843}, {12,82,8675,8606,1568}, {50,77,8440,7317,7843}, {129,48,2964,9940,7843}, {293,150,7675,592,7843}}},
    {"aurea.distort.warp_chroma", 0, R"j([])j",
     {{45,147,2630,2025,7843}, {44,67,8632,5916,1568}, {252,155,826,834,1568}, {188,132,7937,1942,7843}, {191,110,9226,6235,1568},
      {226,5,6907,9338,7843}, {12,82,8938,6810,7843}, {155,69,3777,502,7843}, {50,77,7232,7655,7843}, {129,48,641,7227,7843}}},
    {"aurea.blur.distort_blur", 0, R"j([])j",
     {{44,67,9355,5595,3514}, {159,19,339,4157,4426}, {191,110,8902,5795,1568}, {226,5,6980,8571,7487}, {12,82,7843,6698,5487},
      {174,146,8078,976,7843}, {25,27,5059,1258,4871}, {309,52,489,1368,1568}, {49,24,7451,2159,6754}, {314,53,1098,3144,1568}}},
    {"aurea.color.dog_vision", 0, R"j([{"param":"channels","type":"Enum","value":1},{"param":"rotate_channels","type":"Float","value":0.07)j"
     R"j(},{"param":"blur_channel1","type":"Float","value":4.0},{"param":"blur_channel2","type":"Float","valu)j"
     R"j(e":9.5},{"param":"mix_original","type":"Float","value":0.2},{"param":"brightness","type":"Float","va)j"
     R"j(lue":1.2},{"param":"offset_darks","type":"Float","value":0.1},{"param":"saturation","type":"Float",")j"
     R"j(value":1.4},{"param":"weight_red","type":"Float","value":1.2},{"param":"weight_green","type":"Float")j"
     R"j(,"value":0.8}])j",
     {{45,147,4176,5405,8149}, {44,67,10000,6720,2030}, {252,155,3313,3209,2729}, {188,132,9124,5971,7096}, {191,110,10000,6699,2189},
      {226,5,9509,9735,9248}, {12,82,10000,8934,8630}, {155,69,4443,4850,8042}, {50,77,10000,9136,8361}, {129,48,2457,7613,9979}}},
    {"aurea.color.vintage_2strip", 0, R"j([{"param":"amount","type":"Float","value":0.8},{"param":"red_filter","type":"Color","value":[1.0,0.0)j"
     R"j(21219,0.003035,1]},{"param":"red_dye","type":"Color","value":[0.871367,0.012983,0.006995,1]},{"param)j"
     R"j(":"cyan_dye","type":"Color","value":[0.006995,0.57758,0.791298,1]},{"param":"brightness","type":"Flo)j"
     R"j(at","value":1.1},{"param":"saturation","type":"Float","value":1.2},{"param":"offset_darks","type":"F)j"
     R"j(loat","value":0.1}])j",
     {{45,147,4005,4123,5594}, {44,67,9839,4903,4328}, {252,155,2685,2771,2779}, {188,132,7785,3535,5032}, {191,110,9263,5032,4445},
      {226,5,7801,8023,8655}, {12,82,8420,6793,7648}, {155,69,4277,3027,4705}, {50,77,8667,7193,7966}, {129,48,2580,7356,8229}}},
    {"aurea.color.vintage_3strip", 0, R"j([{"param":"amount","type":"Float","value":0.8},{"param":"key_density","type":"Float","value":0.4},{")j"
     R"j(param":"brightness","type":"Float","value":1.2},{"param":"tint","type":"Color","value":[1.0,0.791298)j"
     R"j(,0.57758,1]},{"param":"saturation","type":"Float","value":0.8},{"param":"offset_darks","type":"Float)j"
     R"j(","value":0.1}])j",
     {{45,147,3176,2537,7122}, {44,67,10000,4821,2433}, {252,155,2535,2844,2037}, {188,132,6761,2088,5779}, {191,110,10000,5286,2453},
      {226,5,8016,9776,7316}, {12,82,8813,6515,6974}, {155,69,3169,1644,6651}, {50,77,9275,7380,7036}, {129,48,2670,7875,7328}}},
    {"aurea.color.zebrafy", 15, R"j([{"param":"source_blur","type":"Float","value":3.0},{"param":"frequency","type":"Float","value":2.5})j"
     R"j(,{"param":"phase","type":"Float","value":0.1},{"param":"phase_speed","type":"Float","value":0.4},{"p)j"
     R"j(aram":"brightness","type":"Float","value":0.9},{"param":"color","type":"Color","value":[1.0,0.57758,)j"
     R"j(0.127438,1]},{"param":"offset","type":"Float","value":0.1},{"param":"scale_by_source","type":"Float")j"
     R"j(,"value":0.6},{"param":"scale_amp","type":"Float","value":1.5},{"param":"mix_source","type":"Float",)j"
     R"j("value":0.2}])j",
     {{45,147,6199,5015,4237}, {44,67,2728,1925,1120}, {252,155,1176,1298,1120}, {191,110,2584,1963,1115}, {226,5,9396,8188,5192},
      {155,69,3663,2599,3205}, {50,77,8971,7408,4939}, {129,48,1691,2847,2635}, {174,146,7746,5098,4459}, {25,27,2349,1433,1324}}},
    {"aurea.color.zebrafy_color", 15, R"j([{"param":"source_blur","type":"Float","value":3.0},{"param":"frequency","type":"Float","value":2.0})j"
     R"j(,{"param":"freq_red","type":"Float","value":1.3},{"param":"phase","type":"Float","value":0.1},{"para)j"
     R"j(m":"phase_red","type":"Float","value":0.1},{"param":"phase_green","type":"Float","value":0.2},{"para)j"
     R"j(m":"phase_speed","type":"Float","value":0.4},{"param":"brightness","type":"Float","value":0.9},{"par)j"
     R"j(am":"color","type":"Color","value":[1.0,0.57758,0.127438,1]},{"param":"offset","type":"Float","value)j"
     R"j(":0.1},{"param":"saturation","type":"Float","value":1.3},{"param":"scale_by_source","type":"Float",")j"
     R"j(value":0.6},{"param":"scale_amp","type":"Float","value":1.5},{"param":"mix_source","type":"Float","v)j"
     R"j(alue":0.2}])j",
     {{226,5,2068,2649,5583}, {25,27,8559,3491,348}, {173,135,10000,1067,2400}, {239,35,10000,1082,2418}, {175,11,4947,3659,520},
      {176,24,1653,2310,5087}, {44,153,1514,1730,1250}, {66,41,10000,1510,4886}, {109,123,1818,4434,4735}, {10,5,5084,1181,848}}},
    {"aurea.stylize.band_pass", 0, R"j([{"param":"blur_amount1","type":"Float","value":2.0},{"param":"blur_amount2","type":"Float","value":)j"
     R"j(12.0},{"param":"blur_rel_x","type":"Float","value":1.5},{"param":"blur_rel_y","type":"Float","value")j"
     R"j(:0.5},{"param":"brightness","type":"Float","value":2.0},{"param":"saturation","type":"Float","value")j"
     R"j(:0.6},{"param":"offset_darks","type":"Float","value":0.4}])j",
     {{44,67,4267,3625,594}, {252,155,3568,3024,1631}, {191,110,3917,3839,2076}, {226,5,4599,5582,6788}, {12,82,4152,4113,5740},
      {155,69,4067,3083,7222}, {25,27,3512,3437,0}, {49,24,4186,4133,5820}, {112,158,4262,4347,6138}, {249,5,4462,3182,2196}}},
    {"aurea.light.glow_orthicon", 0, R"j([{"param":"darkness","type":"Float","value":1.5},{"param":"color","type":"Color","value":[0.045186,0)j"
     R"j(.0,0.187821,1]},{"param":"threshold","type":"Float","value":0.4},{"param":"threshold_color","type":")j"
     R"j(Color","value":[0.0,0.006995,0.0,1]},{"param":"width","type":"Float","value":14.5},{"param":"protect)j"
     R"j(_width","type":"Float","value":0.2},{"param":"protect_amount","type":"Float","value":0.7},{"param":")j"
     R"j(width_x","type":"Float","value":1.5},{"param":"width_y","type":"Float","value":0.6}])j",
     {{45,147,2704,2067,7264}, {44,67,4878,1508,0}, {252,155,1039,357,0}, {188,132,4231,0,7036}, {191,110,3608,955,0},
      {226,5,3480,4494,6479}, {12,82,3405,1713,6089}, {155,69,3046,0,7149}, {50,77,3615,1961,6786}, {129,48,451,3847,7154}}},
    {"aurea.stylize.edge_colorize", 0, R"j([{"param":"edge_smooth","type":"Float","value":1.5},{"param":"brightness","type":"Float","value":3.0)j"
     R"j(},{"param":"rotate_colors","type":"Angle","value":30.0},{"param":"background","type":"Color","value")j"
     R"j(:[0.006995,0.021219,0.045186,1]},{"param":"top","type":"Color","value":[1.0,0.57758,0.0,1]},{"param")j"
     R"j(:"right","type":"Color","value":[0.0,1.0,0.127438,1]}])j",
     {{44,67,1374,1883,2177}, {252,155,2905,1512,1377}, {191,110,686,3863,2798}, {226,5,1540,2987,2298}, {12,82,2095,1927,1864},
      {155,69,732,2399,2511}, {129,48,661,3099,2641}, {44,110,894,3090,2675}, {309,52,2211,1180,1673}, {274,26,1596,1452,2053}}},
    {"aurea.stylize.edges_in_direction", 0, R"j([{"param":"edge_smooth","type":"Float","value":1.5},{"param":"brightness","type":"Float","value":3.0)j"
     R"j(},{"param":"saturation","type":"Float","value":0.5},{"param":"offset_color","type":"Color","value":[)j"
     R"j(0.012983,0.006995,0.003035,1]},{"param":"direction","type":"Point2D","value":[0.25,0.166666666666666)j"
     R"j(66]},{"param":"bidirectional","type":"Bool","value":true}])j",
     {{44,67,2819,2341,1105}, {252,155,3836,5385,2120}, {191,110,3447,4220,1731}, {226,5,3137,3288,1421}, {12,82,2759,2154,1043},
      {155,69,3177,3408,1461}, {129,48,3007,2900,1291}, {44,110,2979,2814,1263}, {309,52,3587,4645,1873}, {274,26,3383,4026,1667}}},
    {"aurea.stylize.edge_detect_double", 0, R"j([{"param":"edge_smooth1","type":"Float","value":2.5},{"param":"edge_smooth2","type":"Float","value":)j"
     R"j(1.0},{"param":"brightness1","type":"Float","value":2.0},{"param":"brightness2","type":"Float","value)j"
     R"j(":1.2},{"param":"saturation","type":"Float","value":0.5},{"param":"threshold1","type":"Float","value)j"
     R"j(":0.05},{"param":"threshold2","type":"Float","value":0.05}])j",
     {{226,5,0,0,0}, {12,82,0,0,0}, {314,53,0,0,0}, {112,158,0,0,0}, {249,5,350,0,0},
      {147,142,0,0,0}, {310,127,0,0,0}, {67,96,0,0,0}, {188,126,0,0,0}, {228,156,0,0,0}}},
    {"aurea.distort.flys_eye_rect", 0, R"j([{"param":"tile_frequency","type":"Float","value":5.0},{"param":"tile_rel_height","type":"Float","va)j"
     R"j(lue":0.7},{"param":"tile_shift","type":"Point2D","value":[0.46875,0.4444444444444444]},{"param":"ins)j"
     R"j(ide_zdist","type":"Float","value":1.5},{"param":"inside_rotate","type":"Angle","value":20.0},{"param)j"
     R"j(":"overall_zdist","type":"Float","value":0.8}])j",
     {{44,67,7142,6034,1568}, {159,19,96,4595,1568}, {191,110,7780,7983,7843}, {226,5,8768,7563,1568}, {155,69,3112,1530,7843},
      {50,77,4679,8665,1568}, {25,27,8481,2586,1568}, {44,110,4639,9546,1568}, {119,89,2009,197,1568}, {142,150,5631,7111,1568}}},
    {"aurea.distort.flys_eye_hex", 0, R"j([{"param":"tile_frequency","type":"Float","value":5.0},{"param":"tile_rel_height","type":"Float","va)j"
     R"j(lue":0.8},{"param":"tile_shift","type":"Point2D","value":[0.46875,0.4444444444444444]},{"param":"til)j"
     R"j(e_rotate","type":"Angle","value":15.0},{"param":"edge_softness","type":"Float","value":0.3},{"param")j"
     R"j(:"inside_zdist","type":"Float","value":1.5},{"param":"inside_rotate","type":"Angle","value":20.0},{")j"
     R"j(param":"overall_zdist","type":"Float","value":0.8}])j",
     {{45,147,1687,4378,1577}, {44,67,5318,9102,1568}, {188,132,7317,342,1568}, {155,69,3112,1530,7843}, {49,24,7211,5998,1568},
      {81,166,5440,6979,7843}, {213,15,5483,3950,7843}, {163,83,6509,4377,7843}, {175,11,539,2707,1568}, {46,30,7395,5207,7843}}},
    {"aurea.distort.flys_eye_circles", 0, R"j([{"param":"tile_frequency","type":"Float","value":5.0},{"param":"tile_rel_height","type":"Float","va)j"
     R"j(lue":0.8},{"param":"tile_shift","type":"Point2D","value":[0.46875,0.4444444444444444]},{"param":"cir)j"
     R"j(cle_overlap","type":"Enum","value":1},{"param":"circle_radius","type":"Float","value":0.9},{"param":)j"
     R"j("edge_softness","type":"Float","value":0.3},{"param":"inside_zdist","type":"Float","value":1.5},{"pa)j"
     R"j(ram":"inside_rotate","type":"Angle","value":20.0},{"param":"overall_zdist","type":"Float","value":0.)j"
     R"j(8}])j",
     {{44,67,8679,9913,2891}, {155,69,5163,2726,8877}, {25,27,9173,3043,1568}, {239,35,9670,8740,2891}, {198,94,9924,9701,2891},
      {142,150,9957,9721,9535}, {47,33,9759,7050,2891}, {249,5,9265,5904,1568}, {81,166,5185,8585,8180}, {213,15,6258,5485,2030}}},
    {"aurea.distort.kaleido_radial", 15, R"j([{"param":"center","type":"Point2D","value":[0.46875,0.4444444444444444]},{"param":"zdist","type":"F)j"
     R"j(loat","value":0.6},{"param":"slices","type":"Float","value":5.0},{"param":"rotate","type":"Angle","v)j"
     R"j(alue":20.0},{"param":"rotate_kaleido","type":"Angle","value":10.0},{"param":"rotate_inside","type":")j"
     R"j(Angle","value":15.0},{"param":"shift_inside","type":"Point2D","value":[0.53125,0.5277777777777778]},)j"
     R"j({"param":"amount","type":"Float","value":0.9}])j",
     {{44,67,2348,9476,1568}, {252,155,4564,9051,1568}, {188,132,6469,912,1568}, {12,82,2772,3535,7777}, {50,77,2238,9461,1568},
      {174,146,7184,2188,7843}, {25,27,3390,8927,1568}, {44,110,1127,7514,7843}, {239,35,1536,7744,1568}, {299,75,197,2406,7843}}},
    {"aurea.distort.stretch_frame_edges", 0, R"j([{"param":"center_squeeze","type":"Float","value":1.6},{"param":"center_width","type":"Float","value)j"
     R"j(":0.3},{"param":"border_width","type":"Float","value":0.1},{"param":"shift_x","type":"Float","value")j"
     R"j(:0.1},{"param":"smooth","type":"Float","value":0.8}])j",
     {{45,147,0,0,0}, {44,67,0,0,0}, {159,19,1722,7184,1568}, {191,110,8561,5122,1568}, {226,5,9227,3226,1568},
      {12,82,0,0,0}, {155,69,1447,3953,1568}, {129,48,5094,7729,7843}, {25,27,0,0,0}, {44,110,0,0,0}}},
    {"aurea.distort.warp_waves2", 15, R"j([{"param":"a_amplitude","type":"Float","value":0.04},{"param":"a_frequency","type":"Float","value":4)j"
     R"j(.0},{"param":"a_angle","type":"Angle","value":30.0},{"param":"a_displace_angle","type":"Angle","valu)j"
     R"j(e":60.0},{"param":"a_phase","type":"Float","value":0.2},{"param":"a_phase_speed","type":"Float","val)j"
     R"j(ue":0.5},{"param":"b_amplitude","type":"Float","value":0.06},{"param":"b_frequency","type":"Float",")j"
     R"j(value":2.0},{"param":"b_angle","type":"Angle","value":80.0},{"param":"b_displace_angle","type":"Angl)j"
     R"j(e","value":10.0},{"param":"b_phase","type":"Float","value":0.1},{"param":"b_phase_speed","type":"Flo)j"
     R"j(at","value":-0.7},{"param":"zdist","type":"Float","value":0.9},{"param":"wrap_x","type":"Enum","valu)j"
     R"j(e":1},{"param":"wrap_y","type":"Enum","value":0}])j",
     {{45,147,3032,1078,1568}, {188,132,9192,6064,1568}, {191,110,9305,6627,1568}, {155,69,4426,795,1568}, {50,77,6649,8358,1568},
      {173,135,9867,6236,1568}, {44,110,4339,4855,7843}, {239,35,9685,6340,7843}, {299,75,414,2695,7843}, {274,26,7117,2824,1568}}},
    {"aurea.distort.warp_puddle", 15, R"j([{"param":"amplitude","type":"Float","value":0.08},{"param":"frequency","type":"Float","value":5.0},)j"
     R"j({"param":"rel_height","type":"Float","value":0.6},{"param":"rotate","type":"Angle","value":30.0},{"p)j"
     R"j(aram":"center","type":"Point2D","value":[0.46875,0.4444444444444444]},{"param":"phase","type":"Float)j"
     R"j(","value":0.2},{"param":"phase_speed","type":"Float","value":0.5},{"param":"inner_radius","type":"Fl)j"
     R"j(oat","value":20.0},{"param":"inner_softness","type":"Float","value":30.0},{"param":"outer_radius","t)j"
     R"j(ype":"Float","value":120.0},{"param":"outer_softness","type":"Float","value":60.0},{"param":"zdist",)j"
     R"j("type":"Float","value":0.9},{"param":"wrap_x","type":"Enum","value":0},{"param":"wrap_y","type":"Enu)j"
     R"j(m","value":1}])j",
     {{45,147,2280,1498,7843}, {252,155,1164,535,1568}, {12,82,9637,7127,1568}, {50,77,5764,8910,1568}, {25,27,6705,1755,7843},
      {44,110,4887,6712,7843}, {239,35,9785,6138,7843}, {299,75,469,4500,7843}, {309,52,1033,4011,7843}, {274,26,6574,3220,7843}}},
    {"aurea.distort.warp_puff", 0, R"j([{"param":"direction","type":"Enum","value":1},{"param":"amount","type":"Float","value":0.7},{"param)j"
     R"j(":"smoothness","type":"Float","value":10.0},{"param":"rotate_direction","type":"Angle","value":40.0})j"
     R"j(])j",
     {{44,67,8535,6005,1568}, {188,132,6067,5301,7843}, {191,110,6728,992,1568}, {50,77,7646,6340,7843}, {210,92,5610,2081,1568},
      {89,152,984,3257,7843}, {213,15,5360,6922,1568}, {147,142,9473,2508,7843}, {310,13,596,590,7843}, {188,26,1859,870,7843}}},
    {"aurea.distort.warp_chroma", 0, R"j([{"param":"steps","type":"Int","value":7},{"param":"center","type":"Point2D","value":[0.46875,0.4444)j"
     R"j(444444444444]},{"param":"from_zdist","type":"Float","value":0.8},{"param":"from_rotate","type":"Angl)j"
     R"j(e","value":12.0},{"param":"from_shift_x","type":"Float","value":10.0},{"param":"from_shift_y","type")j"
     R"j(:"Float","value":-5.0},{"param":"to_zdist","type":"Float","value":1.1},{"param":"to_rotate","type":")j"
     R"j(Angle","value":-10.0},{"param":"to_shift_x","type":"Float","value":4.0},{"param":"to_shift_y","type")j"
     R"j(:"Float","value":8.0},{"param":"warp_amount","type":"Float","value":0.8},{"param":"brightness","type)j"
     R"j(":"Float","value":0.9},{"param":"color1","type":"Color","value":[1.0,0.215861,0.0,1]},{"param":"colo)j"
     R"j(r2","type":"Color","value":[0.0,1.0,0.215861,1]},{"param":"color3","type":"Color","value":[0.031896,)j"
     R"j(0.0,1.0,1]},{"param":"white_balance","type":"Bool","value":true},{"param":"wrap_x","type":"Enum","va)j"
     R"j(lue":2},{"param":"wrap_y","type":"Enum","value":2},{"param":"filter","type":"Bool","value":true}])j",
     {{45,147,1947,2188,5591}, {252,155,1168,3830,2859}, {191,110,8525,7714,1504}, {12,82,7627,6450,4086}, {155,69,2589,1627,7059},
      {50,77,6213,6943,4059}, {293,150,2602,4567,3112}, {174,146,8394,3265,7059}, {25,27,5992,1634,4808}, {239,35,7343,6488,3811}}},
    {"aurea.blur.distort_blur", 0, R"j([{"param":"blur_amount","type":"Float","value":0.7},{"param":"warp_amount","type":"Float","value":0.)j"
     R"j(3},{"param":"blur_lens","type":"Float","value":10.0},{"param":"rotate_direction","type":"Angle","val)j"
     R"j(ue":40.0},{"param":"amount_rel_x","type":"Float","value":0.6},{"param":"amount_rel_y","type":"Float")j"
     R"j(,"value":1.3}])j",
     {{226,5,6800,9105,7843}, {12,82,7842,7643,5276}, {155,69,3399,1051,7843}, {50,77,8276,8202,7647}, {173,135,9547,5557,2421},
      {44,110,6128,7884,4674}, {198,94,9401,8736,3832}, {49,24,7959,2179,7843}, {163,27,1250,2771,7843}, {314,53,1826,4271,5403}}},
};

u8 triangle(u32 v) { v %= 510; return static_cast<u8>(v < 256 ? v : 510 - v); }
ImagePixels fixture() {
    ImagePixels p;
    p.width = 320;
    p.height = 180;
    p.rgba.reserve(320 * 180 * 4);
    for (u32 y = 0; y < 180; ++y)
        for (u32 x = 0; x < 320; ++x)
            p.rgba.insert(p.rgba.end(), {triangle(x * 3 + y * 2), triangle(x * x / 64 + y * y / 40),
                                         static_cast<u8>((x / 20 + y / 15) & 1 ? 200 : 40), 255});
    return p;
}
/// Cenário suave com um disco recortado, para alfa e resolução reduzida.
ImagePixels disc() {
    ImagePixels p;
    p.width = 320;
    p.height = 180;
    for (u32 y = 0; y < 180; ++y)
        for (u32 x = 0; x < 320; ++x) {
            const f32 d = 80.0f - std::hypot(static_cast<f32>(x) - 159.5f, static_cast<f32>(y) - 89.5f);
            p.rgba.insert(p.rgba.end(), {triangle(x), triangle(y * 2), triangle(x + y), static_cast<u8>(std::clamp(d + 0.5f, 0.0f, 1.0f) * 255.0f)});
        }
    return p;
}

} // namespace fx115_test

AUREA_TEST(Fx115Gpu, MatchesTheMeasuredReference) {
    if (!gpu().ok) return;
    using namespace fx115_test;
    Scene scene(320, 180, 30.0);
    scene.comp->set_transparent_background(true);
    const LayerId layer = scene.image(fixture(), 160.0f, 90.0f);
    for (const Case& c : kCases) {
        const ParameterRegistry* registry = gpu().effects.params(gpu().effects.find_key(c.key));
        AUREA_CHECK_MSG(registry != nullptr, c.key);
        if (!registry) continue;
        scene.comp->layer(layer)->effects.clear();
        EffectInstance& effect = scene.add_effect(layer, c.key);
        json::Value params;
        AUREA_CHECK(json::parse(c.params, params));
        const std::string error = sapphire_oracle_test::apply_parameters(params, *registry, effect);
        AUREA_CHECK_MSG(error.empty(), error.c_str());
        const FloatImage image = scene.render(FrameIndex{static_cast<i64>(c.frame)}, 1, true);
        AUREA_CHECK(all_finite(image));
        f32 mean = 0.0f, worst = 0.0f;
        for (const Sample& s : c.points) {
            const f32* px = image.at(s.x, s.y);
            const u16 want[3] = {s.r, s.g, s.b};
            for (u32 i = 0; i < 3; ++i) {
                const f32 d = 255.0f * std::abs(Color::linear_to_srgb(std::clamp(px[i], 0.0f, 1.0f)) - static_cast<f32>(want[i]) * 1e-4f);
                mean += d / 30.0f;
                worst = std::max(worst, d);
            }
        }
        std::printf("\n      %-36s %s medio %.3f maximo %.3f", c.key, c.params[1] == ']' ? "padrao" : "tudo  ", mean, worst);
        AUREA_CHECK_MSG(worst < 1.0f, c.key);
    }
    std::printf("\n      ");
}

AUREA_TEST(Fx115Gpu, KeepsAlphaAndTheSameLookInTheReducedPreview) {
    if (!gpu().ok) return;
    using namespace fx115_test;
    Scene scene(320, 180, 30.0);
    scene.comp->set_transparent_background(true);
    const LayerId layer = scene.image(disc(), 160.0f, 90.0f);
    const std::string last = std::end(kCases)[-1].key;
    for (const Case& c : kCases) {
        scene.comp->layer(layer)->effects.clear();
        scene.add_effect(layer, c.key);
        const FloatImage full = scene.render(FrameIndex{0}, 1, true), half = scene.render(FrameIndex{0}, 2);
        AUREA_CHECK(all_finite(full) && all_finite(half));
        bool premultiplied = true;
        for (usize i = 0; i < full.px.size(); i += 4)
            for (u32 k = 0; k < 3; ++k) premultiplied = premultiplied && full.px[i + k] >= -1e-4f && full.px[i + k] <= full.px[i + 3] + 2e-3f;
        AUREA_CHECK_MSG(premultiplied, c.key);
        f64 diff = 0.0;
        for (u32 y = 0; y < half.height; ++y)
            for (u32 x = 0; x < half.width; ++x)
                for (u32 k = 0; k < 4; ++k) {
                    const f32 want = 0.25f * (full.at(2 * x, 2 * y)[k] + full.at(2 * x + 1, 2 * y)[k] + full.at(2 * x, 2 * y + 1)[k] + full.at(2 * x + 1, 2 * y + 1)[k]);
                    diff += std::abs(want - half.at(x, y)[k]);
                }
        diff *= 255.0 / (half.width * half.height * 4.0);
        std::printf("\n      %-36s metade da resolucao: diferenca %.2f", c.key, diff);
        AUREA_CHECK_MSG(diff < 4.0, c.key);
        if (last == c.key) break; // os vinte do caso padrão
    }
    std::printf("\n      ");
}
