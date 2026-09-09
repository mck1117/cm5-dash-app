#include <gtest/gtest.h>

#include "net/channel_publisher.h"
#include "net/interfaces.h"
#include "net/network_channel_provider.h"
#include "test_helpers.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <optional>
#include <thread>

using namespace std::chrono_literals;

namespace
{

// Publisher and provider talk over loopback rather than a real broadcast address: the protocol
// and the plumbing are identical either way, and a test that needs an actual NIC (and a
// cooperating network) isn't a test.
net::PublisherOptions loopbackPublisher(uint16_t port)
{
    net::PublisherOptions options;
    options.port = port;
    options.rateHz = 200.0;
    options.metadataRateHz = 100.0;
    options.destinationOverride = "127.0.0.1";
    return options;
}

net::ProviderOptions receiverOn(uint16_t port, int discoveryTimeoutMs = 3000)
{
    net::ProviderOptions options;
    options.port = port;
    options.discoveryTimeoutMs = discoveryTimeoutMs;
    options.timeoutMs = 60000; // long, so a slow test machine can't expire values mid-assert
    return options;
}

// Asks the kernel for a port nothing is using, so tests don't collide with each other or with a
// dash running on the same machine.
uint16_t freePort()
{
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    EXPECT_GE(fd, 0);

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;

    EXPECT_EQ(bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)), 0);

    socklen_t length = sizeof(address);
    EXPECT_EQ(getsockname(fd, reinterpret_cast<sockaddr*>(&address), &length), 0);

    const uint16_t port = ntohs(address.sin_port);
    close(fd);
    return port;
}

// UDP gives no delivery guarantee even on loopback, and the publisher's thread has to be
// scheduled, so everything here is "eventually" rather than "immediately".
template <typename Predicate> bool waitFor(Predicate predicate, std::chrono::milliseconds limit = 3000ms)
{
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (predicate())
        {
            return true;
        }
        std::this_thread::sleep_for(5ms);
    }
    return predicate();
}

} // namespace

TEST(NetChannelsTest, ReceiverRebuildsTheChannelListFromMetadata)
{
    const uint16_t port = freePort();

    TestChannelProvider source;
    source.addChannel("RPM", "rpm", 60000, 0);
    source.addChannel("OilPress", "bar", 60000, 2);

    net::ChannelPublisher publisher(source, loopbackPublisher(port));
    net::NetworkChannelProvider receiver(receiverOn(port));

    const auto received = receiver.getChannels();
    ASSERT_EQ(received.size(), 2u);

    EXPECT_EQ(received[0]->name(), "RPM");
    EXPECT_EQ(received[0]->units(), "rpm");
    EXPECT_EQ(received[0]->digits(), 0u);

    EXPECT_EQ(received[1]->name(), "OilPress");
    EXPECT_EQ(received[1]->units(), "bar");
    EXPECT_EQ(received[1]->digits(), 2u);

    EXPECT_EQ(receiver.epoch(), publisher.epoch());
    EXPECT_FALSE(receiver.epochChanged());
}

TEST(NetChannelsTest, ValuesArriveAndTrackTheSource)
{
    const uint16_t port = freePort();

    TestChannelProvider source;
    auto* rpm = source.addChannel("RPM", "rpm", 60000, 0);
    rpm->set(3500);

    net::ChannelPublisher publisher(source, loopbackPublisher(port));
    net::NetworkChannelProvider receiver(receiverOn(port));

    const data::Channel* received = receiver.getChannel("RPM");
    ASSERT_NE(received, nullptr);

    ASSERT_TRUE(waitFor([&] { return received->get() == 3500.0; }));

    rpm->set(6200);
    EXPECT_TRUE(waitFor([&] { return received->get() == 6200.0; }));
}

// A channel the publisher has no reading for is sent as an explicit "nothing", so the receiver
// mirrors it within a frame rather than waiting out its own timeout.
TEST(NetChannelsTest, AbsentValuesArriveAsAbsent)
{
    const uint16_t port = freePort();

    ControllableChannelProvider source;
    auto* present = source.addChannel("Present");
    auto* absent = source.addChannel("Absent");
    present->set(1.0);

    net::ChannelPublisher publisher(source, loopbackPublisher(port));
    net::NetworkChannelProvider receiver(receiverOn(port));

    const data::Channel* receivedPresent = receiver.getChannel("Present");
    const data::Channel* receivedAbsent = receiver.getChannel("Absent");
    ASSERT_NE(receivedPresent, nullptr);
    ASSERT_NE(receivedAbsent, nullptr);

    ASSERT_TRUE(waitFor([&] { return receivedPresent->get().has_value(); }));
    EXPECT_FALSE(receivedAbsent->get().has_value());

    // And back again, without either end reconnecting.
    absent->set(42.0);
    ASSERT_TRUE(waitFor([&] { return receivedAbsent->get() == 42.0; }));

    present->clear();
    EXPECT_TRUE(waitFor([&] { return !receivedPresent->get().has_value(); }));
}

TEST(NetChannelsTest, ADifferentChannelListRaisesEpochChanged)
{
    const uint16_t port = freePort();

    TestChannelProvider first;
    first.addChannel("RPM", "rpm", 60000, 0);

    // Declared before the publisher that will read it: a publisher's thread touches its
    // provider's channels until it is joined, so the provider has to outlive it.
    TestChannelProvider second;
    second.addChannel("RPM", "rpm", 60000, 0);
    second.addChannel("CoolantTemp", "C", 60000, 1);

    auto publisher = std::make_optional<net::ChannelPublisher>(first, loopbackPublisher(port));
    net::NetworkChannelProvider receiver(receiverOn(port));

    ASSERT_EQ(receiver.getChannels().size(), 1u);
    ASSERT_FALSE(receiver.epochChanged());

    // The dash reloads its config and now publishes a different set of channels.
    publisher.reset();
    publisher.emplace(second, loopbackPublisher(port));

    EXPECT_TRUE(waitFor([&] { return receiver.epochChanged(); }));

    // The receiver keeps serving the channels it was built with until whoever owns it rebuilds
    // it -- the pointers its gauges hold have to stay valid until then.
    EXPECT_EQ(receiver.getChannels().size(), 1u);
    EXPECT_NE(receiver.epoch(), publisher->epoch());
}

// Restarting the publisher resets its sequence numbers; the receiver has to notice, or it would
// treat every frame after the restart as stale and reordered.
TEST(NetChannelsTest, RepublishingTheSameChannelListKeepsWorking)
{
    const uint16_t port = freePort();

    TestChannelProvider source;
    auto* rpm = source.addChannel("RPM", "rpm", 60000, 0);
    rpm->set(1000);

    auto publisher = std::make_optional<net::ChannelPublisher>(source, loopbackPublisher(port));
    net::NetworkChannelProvider receiver(receiverOn(port));

    const data::Channel* received = receiver.getChannel("RPM");
    ASSERT_NE(received, nullptr);
    ASSERT_TRUE(waitFor([&] { return received->get() == 1000.0; }));

    publisher.reset();
    rpm->set(2000);
    publisher.emplace(source, loopbackPublisher(port));

    EXPECT_FALSE(receiver.epochChanged()); // same channels, so nothing to rebuild
    EXPECT_TRUE(waitFor([&] { return received->get() == 2000.0; }));
}

TEST(NetChannelsTest, NoPublisherLeavesTheProviderEmptyRatherThanFailing)
{
    net::NetworkChannelProvider receiver(receiverOn(freePort(), 100));

    EXPECT_TRUE(receiver.getChannels().empty());
    EXPECT_FALSE(receiver.epochChanged());
}

// A receiver that came up before the dash did picks it up when it appears, the same way a
// changed channel list is picked up.
TEST(NetChannelsTest, APublisherAppearingLaterRaisesEpochChanged)
{
    const uint16_t port = freePort();

    net::NetworkChannelProvider receiver(receiverOn(port, 100));
    ASSERT_TRUE(receiver.getChannels().empty());

    TestChannelProvider source;
    source.addChannel("RPM", "rpm", 60000, 0);
    net::ChannelPublisher publisher(source, loopbackPublisher(port));

    EXPECT_TRUE(waitFor([&] { return receiver.epochChanged(); }));
}

TEST(NetChannelsTest, SelectingAnUnknownInterfaceFails)
{
    EXPECT_THROW(net::selectBroadcastInterface("definitely-not-an-interface"), std::runtime_error);
}

TEST(NetChannelsTest, EnumeratedInterfacesAreUsable)
{
    for (const net::BroadcastInterface& candidate : net::broadcastInterfaces())
    {
        EXPECT_FALSE(candidate.name.empty());
        EXPECT_FALSE(candidate.broadcast.empty());

        // Whatever getifaddrs() reported, asking for it by name has to return it.
        EXPECT_EQ(net::selectBroadcastInterface(candidate.name).broadcast, candidate.broadcast);
    }
}
