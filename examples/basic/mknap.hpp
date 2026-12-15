// Reader and checker for the multi-dimensional 0/1 knapsack instances of
// data/knapsack/mknap1-*.txt (OR-Library mknap1, one instance per file), shared
// by knapsack.cpp and knapsackOpt.cpp.
// Format: n m opt, then the n profits, then m rows of n weights, then the m capacities.
#pragma once

#include <fstream>
#include <iostream>
#include <string>
#include <vector>

struct MKnap {
   int n = 0, m = 0, opt = 0;
   std::vector<int> p;               // profit of each item
   std::vector<std::vector<int>> r;  // r[i][j]: weight of item j in dimension i
   std::vector<int> b;               // capacity of each dimension
};

// The six instances objcp's examples choose from with -q0..-q5.
inline const char* mknapFile(int k)
{
   static const char* files[6] = {"mknap1-0.txt", "mknap1-2.txt", "mknap1-3.txt",
                                  "mknap1-4.txt", "mknap1-5.txt", "mknap1-6.txt"};
   return k >= 0 && k < 6 ? files[k] : nullptr;
}

inline bool readMKnap(const std::string& path, MKnap& in)
{
   std::ifstream f(path);
   if (!(f >> in.n >> in.m >> in.opt)) return false;
   in.p.resize(in.n);
   for (auto& v : in.p) f >> v;
   in.r.assign(in.m, std::vector<int>(in.n));
   for (auto& row : in.r)
      for (auto& v : row) f >> v;
   in.b.resize(in.m);
   for (auto& v : in.b) f >> v;
   return bool(f);
}

// Independent check of a 0/1 vector: every capacity is respected; returns the profit.
inline bool checkMKnap(const MKnap& in, const std::vector<int>& x, int& profit)
{
   bool ok = (int)x.size() == in.n;
   profit = 0;
   for (int j = 0; j < in.n && ok; j++) {
      ok &= x[j] == 0 || x[j] == 1;
      profit += in.p[j] * x[j];
   }
   for (int i = 0; i < in.m && ok; i++) {
      int lhs = 0;
      for (int j = 0; j < in.n; j++) lhs += in.r[i][j] * x[j];
      if (lhs > in.b[i]) {
         std::cout << "Check error: dimension " << i << " uses " << lhs << " > " << in.b[i] << std::endl;
         ok = false;
      }
   }
   return ok;
}
