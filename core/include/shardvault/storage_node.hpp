// Storage node (MPI ranks 1..6): serves PUT/GET chunk requests from the coordinator.
#pragma once

#include <string>

namespace shardvault {

// Runs until the coordinator sends kTagShutdown. Chunks are stored under
// <data_dir>/node_<rank>/.
void run_storage_node(int rank, const std::string& data_dir);

}  // namespace shardvault
