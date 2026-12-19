// Phase 0 hello-world: checks that MPI (7 ranks) and OpenMP both work.
// Run: mpiexec -n 7 build\shardvault.exe
#include <mpi.h>
#include <omp.h>

#include <cstdio>
#include <string>

#include "shardvault/config.hpp"

using namespace shardvault;

int main(int argc, char** argv) {
  int provided = 0;
  MPI_Init_thread(&argc, &argv, MPI_THREAD_FUNNELED, &provided);

  int rank = 0, size = 0;
  MPI_Comm_rank(MPI_COMM_WORLD, &rank);
  MPI_Comm_size(MPI_COMM_WORLD, &size);

  if (rank == kCoordinatorRank && size != kNumStorageNodes + 1) {
    std::printf("[warn] expected %d processes, got %d\n", kNumStorageNodes + 1, size);
  }

  // Each node reports to the coordinator: it sends its zone id.
  if (rank != kCoordinatorRank) {
    int zone = zone_of(rank);
    MPI_Send(&zone, 1, MPI_INT, kCoordinatorRank, 0, MPI_COMM_WORLD);
  } else {
    std::printf("rank 0: coordinator (MPI thread level %d)\n", provided);
    for (int src = 1; src < size; ++src) {
      int zone = -1;
      MPI_Recv(&zone, 1, MPI_INT, src, 0, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
      std::printf("rank %d: storage node, zone %c\n", src, zone_name(zone));
    }

    int threads = 0;
#pragma omp parallel
    {
#pragma omp single
      threads = omp_get_num_threads();
    }
    std::printf("OpenMP: %d threads available on coordinator (max %d)\n", threads,
                omp_get_max_threads());
    std::fflush(stdout);
  }

  MPI_Barrier(MPI_COMM_WORLD);
  MPI_Finalize();
  return 0;
}
