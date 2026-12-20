// ShardVault entry point. Start with:  mpiexec -n 7 build\shardvault.exe [options] [command...]
//   options:  --data-dir <dir>   where chunks and metadata live (default: data)
//             --threads <n>      OpenMP threads for hashing (default: all cores)
//             --bridge [port]    serve the dashboard on 127.0.0.1:port (default 7070)
//             --replicas <1..3>  copies per chunk (default 3; experiments only, fresh data dir)
//             --script <file>    run the commands in a file (one per line, # = comment)
//   command:  put / get / ls / status / selftest ... (see 'help'); none = interactive shell
#include <mpi.h>
#include <omp.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "shardvault/config.hpp"
#include "shardvault/coordinator.hpp"
#include "shardvault/storage_node.hpp"

using namespace shardvault;

int main(int argc, char** argv) {
  int provided = 0;
  MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &provided);

  int rank = 0, size = 0;
  MPI_Comm_rank(MPI_COMM_WORLD, &rank);
  MPI_Comm_size(MPI_COMM_WORLD, &size);

  std::string data_dir = "data";
  std::string script;
  int bridge_port = 0;
  int replicas = kReplicationFactor;
  std::vector<std::string> command;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a == "--data-dir" && i + 1 < argc) {
      data_dir = argv[++i];
    } else if (a == "--script" && i + 1 < argc) {
      script = argv[++i];
    } else if (a == "--bridge") {  // optional port; default 7070
      bridge_port = 7070;
      if (i + 1 < argc && std::atoi(argv[i + 1]) > 0) bridge_port = std::atoi(argv[++i]);
    } else if (a == "--replicas" && i + 1 < argc) {
      replicas = std::atoi(argv[++i]);
    } else if (a == "--threads" && i + 1 < argc) {
      omp_set_num_threads(std::max(1, std::atoi(argv[++i])));
    } else {
      command.push_back(a);
    }
  }

  int rc = 0;
  if (size < 2) {
    if (rank == kCoordinatorRank) std::fprintf(stderr, "need at least 2 processes (1 coordinator + 1 node)\n");
    rc = 2;
  } else if (size > kNumStorageNodes + 1) {
    if (rank == kCoordinatorRank)
      std::fprintf(stderr, "at most %d processes are supported\n", kNumStorageNodes + 1);
    rc = 2;
  } else if (replicas < 1 || replicas > kReplicationFactor) {
    if (rank == kCoordinatorRank) std::fprintf(stderr, "--replicas must be 1 to %d\n", kReplicationFactor);
    rc = 2;
  } else if (rank == kCoordinatorRank) {
    Coordinator coordinator(size, data_dir);
    coordinator.set_replicas(replicas);
    coordinator.enable_bridge(bridge_port);
    rc = coordinator.run(command, script);
  } else {
    run_storage_node(rank, data_dir);
  }

  MPI_Finalize();
  return rc;
}
