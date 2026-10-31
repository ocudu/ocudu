// SPDX-FileCopyrightText: Copyright (C) 2021-2026 Software Radio Systems Limited
// SPDX-FileCopyrightText: Copyright (C) 2026 OCUDU contributors
// SPDX-License-Identifier: BSD-3-Clause-Open-MPI

#include "ocudu/ocudulog/ocudulog.h"
#include "ocudu/support/io/sockets.h"
#include "ocudu/support/io/unique_fd.h"
#include <fcntl.h>
#include <gtest/gtest.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>

using namespace ocudu;

namespace {

class sockets_test : public ::testing::Test
{
protected:
  void SetUp() override { ocudulog::init(); }
  void TearDown() override { ocudulog::flush(); }

  ocudulog::basic_logger& logger = ocudulog::fetch_basic_logger("TEST");
};

} // namespace

TEST_F(sockets_test, when_setting_non_blocking_on_a_closed_fd_then_it_fails)
{
  unique_fd closed_fd;
  EXPECT_FALSE(set_non_blocking(closed_fd, logger));

  unique_fd socket_fd{::socket(AF_INET, SOCK_DGRAM, 0)};
  ASSERT_TRUE(socket_fd.is_open());
  ASSERT_TRUE(set_non_blocking(socket_fd, logger));

  int flags = ::fcntl(socket_fd.value(), F_GETFL);
  ASSERT_NE(flags, -1);
  EXPECT_NE(flags & O_NONBLOCK, 0);
}

TEST_F(sockets_test, when_binding_to_an_interface_with_a_closed_fd_then_it_fails)
{
  unique_fd closed_fd;
  EXPECT_FALSE(bind_to_interface(closed_fd, "lo", logger));

  unique_fd socket_fd{::socket(AF_INET, SOCK_DGRAM, 0)};
  ASSERT_TRUE(socket_fd.is_open());
  EXPECT_TRUE(bind_to_interface(socket_fd, "", logger));
  EXPECT_TRUE(bind_to_interface(socket_fd, "auto", logger));

  ASSERT_TRUE(bind_to_interface(socket_fd, "lo", logger));

  char      interface[IFNAMSIZ] = {};
  socklen_t interface_len       = sizeof(interface);
  ASSERT_EQ(::getsockopt(socket_fd.value(), SOL_SOCKET, SO_BINDTODEVICE, interface, &interface_len), 0);
  EXPECT_STREQ(interface, "lo");
}

TEST_F(sockets_test, when_binding_to_an_unknown_interface_then_it_fails)
{
  unique_fd socket_fd{::socket(AF_INET, SOCK_DGRAM, 0)};
  ASSERT_TRUE(socket_fd.is_open());

  EXPECT_FALSE(bind_to_interface(socket_fd, "invalid", logger));
  EXPECT_TRUE(bind_to_interface(socket_fd, "", logger));
  EXPECT_TRUE(bind_to_interface(socket_fd, "auto", logger));

  ASSERT_TRUE(bind_to_interface(socket_fd, "lo", logger));

  char      interface[IFNAMSIZ] = {};
  socklen_t interface_len       = sizeof(interface);
  ASSERT_EQ(::getsockopt(socket_fd.value(), SOL_SOCKET, SO_BINDTODEVICE, interface, &interface_len), 0);
  EXPECT_STREQ(interface, "lo");
}

TEST_F(sockets_test, when_converting_an_unsupported_address_family_then_it_fails)
{
  sockaddr unsupported{};
  unsupported.sa_family = AF_UNIX;

  std::string ip_address;
  EXPECT_FALSE(sockaddr_to_ip_str(&unsupported, ip_address, logger));
  EXPECT_EQ(sockaddr_to_port(&unsupported, logger), 0);

  sockaddr_in ipv4{};
  ipv4.sin_family      = AF_INET;
  ipv4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  ipv4.sin_port        = htons(1234);

  EXPECT_TRUE(sockaddr_to_ip_str(reinterpret_cast<sockaddr*>(&ipv4), ip_address, logger));
  EXPECT_EQ(ip_address, "127.0.0.1");
  EXPECT_EQ(sockaddr_to_port(reinterpret_cast<sockaddr*>(&ipv4), logger), 1234);

  sockaddr_in6 ipv6{};
  ipv6.sin6_family = AF_INET6;
  ipv6.sin6_addr   = in6addr_loopback;
  ipv6.sin6_port   = htons(5678);

  EXPECT_TRUE(sockaddr_to_ip_str(reinterpret_cast<sockaddr*>(&ipv6), ip_address, logger));
  EXPECT_EQ(ip_address, "::1");
  EXPECT_EQ(sockaddr_to_port(reinterpret_cast<sockaddr*>(&ipv6), logger), 5678);
}
