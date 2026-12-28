#ifndef _MESSAGEQUEUE_H_
#define _MESSAGEQUEUE_H_

#include "../util/Notifier.h"

#include <atomic>
#include <memory>
#include <vector>

// Unbounded multi-producer/single-consumer queue with a wakeup a consumer can
// wait on. Producers push onto a lock-free stack; the consumer takes the whole
// stack at once and reverses it into its own FIFO list, so neither side ever
// waits on a lock (the consumer may be the audio thread). The notifier is just
// a signal, raised by every push and cleared by the consumer once it has found
// nothing left. Only one thread may pop.
template <class T>
class MessageQueue {
 public:
  MessageQueue() = default;
  ~MessageQueue() {
    while (Node * n = takeAll()) deleteChain(n);
    deleteChain(local_);
  }

  MessageQueue(const MessageQueue &) = delete;
  MessageQueue & operator=(const MessageQueue &) = delete;

  void push(std::unique_ptr<T> message) {
    auto * node = new Node{nullptr, std::move(message)};
    Node * head = stack_.load(std::memory_order_relaxed);
    do {
      node->next = head;
    } while (!stack_.compare_exchange_weak(head, node, std::memory_order_release, std::memory_order_relaxed));
    notifier_.signal();
  }

  // Several at once, in order: the consumer finds all of them or none.
  void pushAll(std::vector<std::unique_ptr<T>> messages) {
    if (messages.empty()) return;
    Node * oldest = nullptr;
    Node * newest = nullptr;
    for (auto & message : messages) {
      newest = new Node{newest, std::move(message)};
      if (!oldest) oldest = newest;
    }
    Node * head = stack_.load(std::memory_order_relaxed);
    do {
      oldest->next = head;
    } while (!stack_.compare_exchange_weak(head, newest, std::memory_order_release, std::memory_order_relaxed));
    notifier_.signal();
  }

  // What a consumer that waits on more than this queue passes along.
  Notifier & notifier() { return notifier_; }
#ifndef _WIN32
  int getPollFd() const { return notifier_.fd(); }
#endif

  // Waits up to timeout_ms for an event; true if one is available.
  bool wait(int timeout_ms) { return notifier_.wait(timeout_ms); }

  // Blocks until an event is available.
  std::unique_ptr<T> pop() {
    while (true) {
      if (auto e = tryPop()) return e;
      notifier_.wait(-1);
    }
  }

  bool hasEvents() const { return local_ || stack_.load(std::memory_order_acquire); }

  // The next event, or null; never blocks.
  std::unique_ptr<T> tryPop() {
    if (!local_) {
      Node * chain = takeAll();
      while (chain) { // newest first: reverse into arrival order
        Node * next = chain->next;
        chain->next = local_;
        local_ = chain;
        chain = next;
      }
    }
    if (!local_) {
      // Nothing (a push's signal can arrive after its message was taken): lower it, then look again.
      notifier_.clear();
      if (stack_.load(std::memory_order_acquire)) notifier_.signal();
      return nullptr;
    }
    Node * n = local_;
    local_ = n->next;
    auto e = std::move(n->value);
    delete n;
    if (!local_ && !stack_.load(std::memory_order_acquire)) {
      // Drained: lower the signal, then look again in case a push slipped in between.
      notifier_.clear();
      if (stack_.load(std::memory_order_acquire)) notifier_.signal();
    }
    return e;
  }

 private:
  struct Node {
    Node * next;
    std::unique_ptr<T> value;
  };

  Node * takeAll() { return stack_.exchange(nullptr, std::memory_order_acquire); }

  static void deleteChain(Node * n) {
    while (n) {
      Node * next = n->next;
      delete n;
      n = next;
    }
  }

  Notifier notifier_;
  std::atomic<Node *> stack_{nullptr};
  Node * local_ = nullptr; // consumer only
};

#endif
