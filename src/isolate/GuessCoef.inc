// Round 12 ("iso-refine") iteration 3: written by src/isolate/eval/range_study.py fit from the 29 dev windows ONLY (1392
// boxes a player could draw; box 1's margins by range_study.py box1 from the dev windows' own box 1); the 13 eval excerpts
// are only the check. Order: 1, the features of BoxGuessFeatures (SoloMap.h), the bends of SoloMap.cpp GuessFrom. Linear
// quantile regressions at 0.05 / 0.95, widened by the 0.92 quantile of the leave-one-song-out conformity scores; the
// whole-register boxes (SoloMap.cpp InWholeRegister) by their own out-of-song margins instead (kGuessClassLo / Hi).
constexpr double kGuessLo[kGuessFeatures + kGuessBends + 1] = {-5.17036557, 0, 0, -0.118530761, 0, 0.128432402, 0.125020993, 0, 0.439303635, 0.368818375, 0.0353663631, -0.278565713, -0.185353648, 0, 0, 0, -0.848219678, 0.154105286, 0, 0, 0, 0, -0.75263602, 0.0194945353, 0.200932838};
constexpr double kGuessHi[kGuessFeatures + kGuessBends + 1] = {2.24382043, 0, 0, -0.331326251, -0.243714701, 0.964296051, 0, 0, 0.174650628, -0.1370978, 0, 0.0428466418, -0.261160049, 0, -0.0114511856, 0.615272547, 0, -0.0876785903, 0, 0, -0.452884452, 0, 0, -0.181098595, -0.370822654};
constexpr double kGuessAdj = 0.868206;
constexpr double kGuessClassLo = 0.451214, kGuessClassHi = 2.297729;
constexpr double kGuessBox1Lo = 0.000000, kGuessBox1Hi = 0.000000;
constexpr double kGuessFMin[kGuessFeatures] = {-31.240639, -40, -31.286449, -40, -16.33971, -40, -377.537752, 0.167291, 0.101826, -31.567326, -14.103475, -2.321168, -5.295912, -64.885473, 0, 0, 0, 0, 0, -18.687811, -60};
constexpr double kGuessFMax[kGuessFeatures] = {16.10125, -0.000278, 17.555305, 0.000123, 8.591907, -0.023246, -0.121111, 8.147222, 2, 0.44716, -2.323948, 5.459276, 2.688174, 0, 18.818579, 0.99262, 18.993469, 0, 0, 12.953995, -0.121111};
