#include "Physics/CommandQueue.hpp"
#include <glm/glm.hpp>
#include <array>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

namespace
{
void require(bool condition, const char* message)
{ if (!condition) throw std::runtime_error(message); }

struct Receiver
{
    glm::vec3 gravity{0.0f}, translated{0.0f};
    std::string text;
    int ownedValue = 0;
    void setGravity(const glm::vec3& value) { gravity = value; }
    void translate(const glm::vec3& value) { translated += value; }
    int readText(const std::string& value) { text = value; return static_cast<int>(value.size()); }
    void useOwned(std::shared_ptr<int> value) { ownedValue = *value; }
    void writePointer(int* target) { *target = 73; }
    void writeReference(std::reference_wrapper<int> target) { target.get() = 91; }
    int readPointer(const int* target) { return *target; }
};

// Keep producer stack lifetimes distinct from command execution, as they are
// on the real render/physics threads. The old tuple<Args...> retained references
// to a temporary tuple destroyed inside each command constructor.
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
void enqueue(Ge::CommandQueue& queue, Receiver& receiver, std::promise<int>& result)
{
    glm::vec3 gravity(0.0f, -9.81f, 0.0f);
    queue.push(new Ge::MethodCommand<Receiver, const glm::vec3&>(
        &receiver, &Receiver::setGravity, gravity));
    gravity = glm::vec3(999.0f); // Reference method parameters are value snapshots.
    queue.push(new Ge::MethodCommand<Receiver, const glm::vec3&>(
        &receiver, &Receiver::translate, glm::vec3(2.0f, 3.0f, 4.0f)));
    std::string message(256, 'x'); // Heap-backed input must survive its producer.
    queue.push(new Ge::MethodCommandReturn<Receiver, int, const std::string&>(
        &receiver, &Receiver::readText, &result, message));
    message.assign(1024, 'z');
}

void drain(Ge::CommandQueue& queue)
{
    while (std::unique_ptr<Ge::Command> command{queue.tryPop()}) command->execute();
}

void lifetimeAndSnapshots()
{
    Ge::CommandQueue queue;
    Receiver receiver;
    std::promise<int> result;
    auto future = result.get_future();
    enqueue(queue, receiver, result);
    drain(queue);
    require(receiver.gravity == glm::vec3(0.0f, -9.81f, 0.0f), "Gravity lost its queued value snapshot");
    require(receiver.translated == glm::vec3(2.0f, 3.0f, 4.0f), "Temporary translation did not survive enqueue");
    require(future.get() == 256 && receiver.text == std::string(256, 'x'), "Returning command lost its string input");
    require(queue.empty(), "Queue failed to drain");
}

void ownershipAndExplicitBorrowing()
{
    Ge::CommandQueue queue;
    Receiver receiver;
    auto owner = std::make_shared<int>(42);
    std::weak_ptr<int> weak = owner;
    queue.push(new Ge::MethodCommand<Receiver, std::shared_ptr<int>>(
        &receiver, &Receiver::useOwned, owner));
    owner.reset();
    require(!weak.expired(), "Queued command failed to own shared argument");
    int borrowed = 0;
    queue.push(new Ge::MethodCommand<Receiver, int*>(&receiver, &Receiver::writePointer, &borrowed));
    std::promise<int> result;
    auto future = result.get_future();
    queue.push(new Ge::MethodCommandReturn<Receiver, int, const int*>(
        &receiver, &Receiver::readPointer, &result, &borrowed));
    queue.push(new Ge::MethodCommand<Receiver, std::reference_wrapper<int>>(
        &receiver, &Receiver::writeReference, std::ref(borrowed)));
    drain(queue);
    require(receiver.ownedValue == 42 && weak.expired(), "Owned argument did not release with command");
    require(future.get() == 73 && borrowed == 91, "Explicit borrowed arguments or FIFO order changed");
}
}

int main()
{
    try
    {
        lifetimeAndSnapshots();
        ownershipAndExplicitBorrowing();
        std::cout << "Command queue passed: deferred reference snapshots, temporaries, returned results, shared ownership, explicit borrowing and FIFO\n";
    }
    catch (const std::exception& error)
    { std::cerr << "Command queue failed: " << error.what() << '\n'; return 1; }
}
