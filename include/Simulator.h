#pragma once

#include <string>
#include <vector>
#include "DatasetLoader.h"
#include "Graph.h"

namespace Simulator {

Graph buildGraph(const DatasetPaths& paths);
void dumpCSV(const Graph& graph, const std::string& filename);
void runFast(const Graph& graph, const std::vector<std::vector<AS*>>& ranks, const std::string& filename);

}
