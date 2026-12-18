/**
 * @file mpi_pingpong.cpp
 * @brief Minimal 2-rank cross-host MPI ping-pong probe for the local Slurm Docker test harness.
 */

#include <mpi.h>

#include <cstdint>
#include <cstring>
#include <iostream>
#include <set>
#include <string>
#include <vector>

int main(int argc, char** argv) {
  MPI_Init(&argc, &argv);

  int rank = -1;
  int worldSize = 0;
  MPI_Comm_rank(MPI_COMM_WORLD, &rank);
  MPI_Comm_size(MPI_COMM_WORLD, &worldSize);

  char hostBuf[MPI_MAX_PROCESSOR_NAME] = {};
  int hostLen = 0;
  MPI_Get_processor_name(hostBuf, &hostLen);
  const std::string hostName(hostBuf, static_cast<std::size_t>(hostLen));

  std::cout << "rank=" << rank << " host=" << hostName << std::endl;

  if (worldSize < 2) {
    if (rank == 0) {
      std::cerr << "FAIL: expected at least 2 MPI ranks, got " << worldSize << std::endl;
    }
    MPI_Finalize();
    return 1;
  }

  // Gather processor names across all ranks to verify at least 2 distinct hosts.
  constexpr int kNameStride = MPI_MAX_PROCESSOR_NAME;
  std::vector<char> allHosts(static_cast<std::size_t>(worldSize) * kNameStride, '\0');
  MPI_Gather(hostBuf, kNameStride, MPI_CHAR, allHosts.data(), kNameStride, MPI_CHAR, 0,
             MPI_COMM_WORLD);

  // Ping-pong token exchange between rank 0 and rank 1.
  constexpr std::uint64_t kRequestToken = 0x475249444C4F434BULL;  // "GRIDLOCK"
  constexpr std::uint64_t kExpectedReply = kRequestToken ^ 0x5A5A5A5A5A5A5A5AULL;
  int status = 0;

  if (rank == 0) {
    std::uint64_t sendToken = kRequestToken;
    std::uint64_t recvReply = 0;
    MPI_Send(&sendToken, 1, MPI_UINT64_T, 1, 100, MPI_COMM_WORLD);
    MPI_Recv(&recvReply, 1, MPI_UINT64_T, 1, 101, MPI_COMM_WORLD, MPI_STATUS_IGNORE);

    if (recvReply != kExpectedReply) {
      std::cerr << "FAIL: token mismatch on rank 0 (got 0x" << std::hex << recvReply
                << ", expected 0x" << kExpectedReply << ")" << std::dec << std::endl;
      status = 2;
    }

    std::set<std::string> uniqueHosts;
    for (int r = 0; r < worldSize; ++r) {
      const char* entry = allHosts.data() + static_cast<std::size_t>(r) * kNameStride;
      uniqueHosts.emplace(entry);
    }
    if (uniqueHosts.size() < 2) {
      std::cerr << "FAIL: expected at least 2 distinct hostnames, got " << uniqueHosts.size()
                << std::endl;
      status = 3;
    } else if (status == 0) {
      std::cout << "OK: verified ping-pong token across " << uniqueHosts.size()
                << " distinct hosts" << std::endl;
    }
  } else if (rank == 1) {
    std::uint64_t recvToken = 0;
    MPI_Recv(&recvToken, 1, MPI_UINT64_T, 0, 100, MPI_COMM_WORLD, MPI_STATUS_IGNORE);
    const std::uint64_t replyToken = recvToken ^ 0x5A5A5A5A5A5A5A5AULL;
    MPI_Send(&replyToken, 1, MPI_UINT64_T, 0, 101, MPI_COMM_WORLD);
  }

  MPI_Bcast(&status, 1, MPI_INT, 0, MPI_COMM_WORLD);
  MPI_Finalize();
  return status;
}
