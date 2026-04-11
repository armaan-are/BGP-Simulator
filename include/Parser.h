#pragma once

#include <string>
#include "Graph.h"

class Parser {
public:
    static void parseFile(const std::string& filename, Graph& graph);
};

