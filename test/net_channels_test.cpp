#include <gtest/gtest.h>

#include "net/channel_publisher.h"
#include "net/interfaces.h"
#include "net/network_channel_provider.h"
#include "test_helpers.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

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

// A stand-in for getifaddrs(), so a test can bring an interface up, move it, and take it away.
// Read on the publish thread and written from the test, hence the lock.
class FakeInterfaces
{
public:
    void set(std::vector<net::BroadcastInterface> interfaces)
    {
        std::scoped_lock lock(mutex_);
        interfaces_ = std::move(interfaces);
    }

    void clear() { set({}); }

    // Loopback addresses stand in for broadcast addresses: a receiver bound to INADDR_ANY sees
    // datagrams sent to any of 127.0.0.0/8, so the whole publish path runs for real.
    void up(const std::string& name, const std::string& address) { set({{name, address, address}}); }

    std::function<std::vector<net::BroadcastInterface>()> lookup()
    {
        return [this]
        {
            std::scoped_lock lock(mutex_);
            return interfaces_;
        };
    }

private:
    std::mutex mutex_;
    std::vector<net::BroadcastInterface> interfaces_;
};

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

// One publish cycle is one measurement, however many datagrams it's split into: channels from
// different slices of it still share a sample time, so a lat/lon pair a long channel list puts in
// different datagrams reads consistently.
TEST(NetChannelsTest, ChannelsFromOnePublishCycleShareSampleTime)
{
    const uint16_t port = freePort();

    // Enough channels that one cycle can't fit in a single default-size datagram
    TestChannelProvider source;
    auto* lat = source.addChannel("lat", "deg", 60000, 7);
    for (int i = 0; i < 400; ++i)
    {
        source.addChannel("filler" + std::to_string(i), "", 60000, 0)->set(i);
    }
    auto* lon = source.addChannel("lon", "deg", 60000, 7);
    lat->set(47.25);
    lon->set(-123.1);

    net::ChannelPublisher publisher(source, loopbackPublisher(port));
    net::NetworkChannelProvider receiver(receiverOn(port));

    const data::Channel* rxLat = receiver.getChannel("lat");
    const data::Channel* rxLon = receiver.getChannel("lon");
    ASSERT_NE(rxLat, nullptr);
    ASSERT_NE(rxLon, nullptr);

    std::optional<std::array<data::Sample, 2>> r;
    ASSERT_TRUE(waitFor(
        [&]
        {
            r = data::readConsistent<2>({rxLat, rxLon});
            return r.has_value();
        }));
    EXPECT_DOUBLE_EQ((*r)[0].value, 47.25);
    EXPECT_DOUBLE_EQ((*r)[1].value, -123.1);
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

// The case that broke on the car: systemd starts the dash before eth0 exists. Throwing here
// would take the entire config down -- no gauges, no logging -- over a cable that comes up a
// second later.
TEST(NetChannelsTest, ANamedInterfaceThatIsNotUpYetIsNotAnError)
{
    net::PublisherOptions options;
    options.port = freePort();
    options.interfaceName = "definitely-not-an-interface";
    options.resolveInterval = 20ms;

    TestChannelProvider source;
    source.addChannel("RPM", "rpm", 60000, 0);

    net::ChannelPublisher publisher(source, options); // must not throw
    EXPECT_FALSE(publisher.connected());
    EXPECT_TRUE(publisher.destination().empty());
    EXPECT_EQ(publisher.interfaceName(), "definitely-not-an-interface");
}

TEST(NetChannelsTest, PublishingStartsWhenTheNamedInterfaceComesUp)
{
    const uint16_t port = freePort();

    FakeInterfaces interfaces; // starts empty: the network is not up yet

    TestChannelProvider source;
    auto* rpm = source.addChannel("RPM", "rpm", 60000, 0);
    rpm->set(4200);

    net::PublisherOptions options;
    options.port = port;
    options.interfaceName = "eth-test";
    options.resolveInterval = 20ms;
    options.rateHz = 200.0;
    options.metadataRateHz = 100.0;
    options.interfaceLookup = interfaces.lookup();

    net::ChannelPublisher publisher(source, options);
    ASSERT_FALSE(publisher.connected());

    // A receiver that starts before the publisher can send anything finds no channels, exactly
    // as it would if the dash weren't running at all.
    net::NetworkChannelProvider receiver(receiverOn(port, 100));
    ASSERT_TRUE(receiver.getChannels().empty());

    interfaces.up("eth-test", "127.0.0.1");

    ASSERT_TRUE(waitFor([&] { return publisher.connected(); }));
    EXPECT_EQ(publisher.destination(), "127.0.0.1");

    // And the receiver picks it up through the ordinary epoch-changed path.
    EXPECT_TRUE(waitFor([&] { return receiver.epochChanged(); }));
}

TEST(NetChannelsTest, PublishingFollowsTheInterfaceAddressChanging)
{
    const uint16_t port = freePort();

    FakeInterfaces interfaces;
    interfaces.up("eth-test", "127.0.0.2");

    TestChannelProvider source;
    auto* rpm = source.addChannel("RPM", "rpm", 60000, 0);
    rpm->set(1000);

    net::PublisherOptions options;
    options.port = port;
    options.interfaceName = "eth-test";
    options.resolveInterval = 20ms;
    options.rateHz = 200.0;
    options.metadataRateHz = 100.0;
    options.interfaceLookup = interfaces.lookup();

    net::ChannelPublisher publisher(source, options);
    net::NetworkChannelProvider receiver(receiverOn(port));

    const data::Channel* received = receiver.getChannel("RPM");
    ASSERT_NE(received, nullptr);
    ASSERT_EQ(publisher.destination(), "127.0.0.2");
    ASSERT_TRUE(waitFor([&] { return received->get() == 1000.0; }));

    // A new DHCP lease, or the interface coming back on a different network.
    interfaces.up("eth-test", "127.0.0.1");

    ASSERT_TRUE(waitFor([&] { return publisher.destination() == "127.0.0.1"; }));

    rpm->set(2000);
    EXPECT_TRUE(waitFor([&] { return received->get() == 2000.0; }));
}

TEST(NetChannelsTest, TheInterfaceGoingAwayDisconnectsAndIsPickedUpAgain)
{
    FakeInterfaces interfaces;
    interfaces.up("eth-test", "127.0.0.1");

    TestChannelProvider source;
    source.addChannel("RPM", "rpm", 60000, 0);

    net::PublisherOptions options;
    options.port = freePort();
    options.interfaceName = "eth-test";
    options.resolveInterval = 20ms;
    options.interfaceLookup = interfaces.lookup();

    net::ChannelPublisher publisher(source, options);
    ASSERT_TRUE(publisher.connected());

    interfaces.clear();
    ASSERT_TRUE(waitFor([&] { return !publisher.connected(); }));

    interfaces.up("eth-test", "127.0.0.1");
    EXPECT_TRUE(waitFor([&] { return publisher.connected(); }));
}

// Auto-selection is the one case that still has to fail at load time: waiting cannot answer
// "which of these did you mean", and a background thread has no way to report it.
TEST(NetChannelsTest, AutoSelectionStillFailsAtConstruction)
{
    FakeInterfaces interfaces;

    net::PublisherOptions options;
    options.port = freePort();
    options.interfaceLookup = interfaces.lookup(); // unused by auto-selection, which asks the OS

    TestChannelProvider source;
    source.addChannel("RPM", "rpm", 60000, 0);

    // Whether this machine has zero, one, or several real interfaces decides which way it goes;
    // what matters is that the answer arrives now rather than never.
    if (net::broadcastInterfaces().size() == 1)
    {
        net::ChannelPublisher publisher(source, options);
        EXPECT_TRUE(publisher.connected());
        EXPECT_FALSE(publisher.interfaceName().empty());
    }
    else
    {
        EXPECT_THROW(net::ChannelPublisher(source, options), std::runtime_error);
    }
}
