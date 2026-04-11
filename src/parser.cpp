#include "Parser.h"
#include <fstream>
#include <sstream>
#include <iostream>

void Parser::parseFile(const std::string& filename, Graph& graph) {
    std::ifstream file(filename);
    std::string line;

    while (getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;

        std::stringstream ss(line);

        int as1, as2, relationship;
        ss >> as1 >> as2 >> relationship;

        if (relationship == -1) {
            // as1 is provider of as2
            graph.addProviderCustomer(as1, as2);
        } else if (relationship == 0) {
            // peer relationship
            graph.addPeer(as1, as2);
        }
    }
}