// Round 12 ("iso-refine"): written by src/isolate/eval/range_study.py fit from the 29 dev windows ONLY (1392 boxes, 0 of
// them the default box on opening Isolate); the 13 eval excerpts are the check (results/r12/range_check.json).
// Order: 1, then the features of BoxGuessFeatures (SoloMap.h). Quantiles from leave-one-song-out residuals, cover 0.950,
// margin 0.00.
constexpr double kGuessBias[kGuessFeatures + 1] = {-1.84675, -0.00498834, 1.84002, -0.680411, -0.290136, 0.967219, -1.69708, -0.0118052, 0.302528, -0.0270644, 0.306003, -0.359237, -0.132935, 0.169587, -0.133303, 0.0350365, 0.575318, 0.0085712, 0, 0, -0.972212, 0.128173};
constexpr double kGuessSpread[kGuessFeatures + 1] = {1.04889, 0.044678, -0.0811446, -0.132734, 0.186316, 0.165311, -0.208855, 5.19604e-05, -0.0133884, -0.0652745, -0.0609033, 0.112613, 0.009361, -0.00402211, 0.0235535, 0.0492086, 0.159594, -0.0128977, 0, 0, -0.120632, 0.0800006};
constexpr double kGuessQLo = -2.975899, kGuessQHi = 2.616708;
constexpr double kGuessSpreadMin = 0.700, kGuessSpreadMax = 30.000;
constexpr double kGuessFMin[kGuessFeatures] = {-31.2406, -40, -31.2864, -40, -16.3397, -40, -377.538, 0.167291, 0.101826, -31.5673, -14.1035, -2.32117, -5.29591, -64.8855, 0, 0, 0, 0, 0, -18.6878, -60};
constexpr double kGuessFMax[kGuessFeatures] = {16.1013, -0.000278, 17.5553, 0.000123, 8.59191, -0.023246, -0.121111, 8.14722, 2, 0.44716, -2.32395, 5.45928, 2.68817, 0, 18.8186, 0.99262, 18.9935, 0, 0, 12.954, -0.121111};
