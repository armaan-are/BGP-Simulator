#pragma once

#include <deque>
#include <string>
#include "DatasetLoader.h"
#include "Graph.h"

namespace Simulator {

Graph buildGraph(const DatasetPaths& paths);
std::string formatASPath(const std::deque<int>& path);
void dumpCSV(const Graph& graph, const std::string& filename);

}
