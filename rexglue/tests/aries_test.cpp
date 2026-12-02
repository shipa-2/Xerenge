// Unit tests for the aries codec - the wire format every lobby message takes.
//
// ParseFields, FormatFields, Encode, TakeMessage and PlayerId are all pure
// functions over bytes: no server, no sockets, no game. The cases here pin
// down the header layout the client expects, the buffer handling of a stream
// that arrives in fragments, and the id hash the lobby matches players by,
// so a regression fails in CI instead of in someone's online match.
#include "ealobby/aries.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int failures = 0;

void Check(bool ok, const char* what, int line) {
  if (!ok) {
    ++failures;
    std::fprintf(stderr, "aries_test:%d: %s\n", line, what);
  }
}

#define CHECK(cond) Check((cond), #cond, __LINE__)

// The value of a field, or a placeholder that makes a missing key fail the
// comparison instead of throwing out of the test.
std::string Value(const ealobby::Fields& fields, const std::string& key) {
  const auto it = fields.find(key);
  return it == fields.end() ? std::string("<no such field>") : it->second;
}

// A standalone 12-byte header the tests can misstate on purpose - a length
// Encode would never write.
std::vector<uint8_t> MakeHeader(const char* command, const char* code,
                                uint32_t length) {
  std::vector<uint8_t> header(ealobby::kHeaderSize);
  for (size_t i = 0; i < 4; ++i) {
    header[i] = uint8_t(command[i]);
    header[4 + i] = uint8_t(code[i]);
  }
  header[8] = uint8_t(length >> 24);
  header[9] = uint8_t(length >> 16);
  header[10] = uint8_t(length >> 8);
  header[11] = uint8_t(length);
  return header;
}

void TestEncodeLayout() {
  std::vector<uint8_t> wire = ealobby::Encode("conn", "X");
  CHECK(ealobby::kHeaderSize == 12);
  CHECK(wire.size() == ealobby::kHeaderSize + 1);
  // command, then a code of four NULs for a request
  CHECK(wire[0] == 'c' && wire[1] == 'o' && wire[2] == 'n' && wire[3] == 'n');
  CHECK(wire[4] == 0 && wire[5] == 0 && wire[6] == 0 && wire[7] == 0);
  const uint32_t length = (uint32_t(wire[8]) << 24) | (uint32_t(wire[9]) << 16) |
                          (uint32_t(wire[10]) << 8) | wire[11];
  CHECK(length == wire.size());
  CHECK(uint32_t(wire[12]) == uint32_t('X'));

  // The name on the wire is four characters: longer ones are cut, shorter
  // ones padded with NULs, the code likewise.
  const std::vector<uint8_t> cut =
      ealobby::Encode("toolong!", "Y", "1234567890");
  CHECK(cut[0] == 't' && cut[1] == 'o' && cut[2] == 'o' && cut[3] == 'l');
  CHECK(cut[4] == '1' && cut[5] == '2' && cut[6] == '3' && cut[7] == '4');
  const std::vector<uint8_t> pad = ealobby::Encode("a", "");
  CHECK(pad[0] == 'a' && pad[1] == 0 && pad[2] == 0 && pad[3] == 0);
}

void TestTakeNeedsAWholeMessage() {
  const std::vector<uint8_t> wire = ealobby::Encode("conn", "BODY");

  // A fragment shorter than the header: nothing to read, buffer untouched.
  const std::vector<uint8_t> fragment(wire.begin(), wire.begin() + 11);
  ealobby::Message message;
  std::vector<uint8_t> stream(fragment);
  CHECK(!ealobby::TakeMessage(&stream, &message));
  CHECK(stream.size() == fragment.size());

  // The header claims more body than arrived: again nothing, untouched.
  stream.assign(wire.begin(), wire.end() - 1);
  CHECK(!ealobby::TakeMessage(&stream, &message));
  CHECK(stream.size() == wire.size() - 1);

  // The missing last byte arrives; the whole message is now taken.
  stream.push_back(wire.back());
  CHECK(stream.size() == wire.size());
  CHECK(ealobby::TakeMessage(&stream, &message));
  CHECK(stream.empty());
  CHECK(message.command == "conn");
  CHECK(message.code == std::string(4, '\0'));
  CHECK(message.body == "BODY");
}

void TestBufferOfTwoMessages() {
  // Commands live in four characters on the wire, so these are four wide.
  std::vector<uint8_t> buffer = ealobby::Encode("conn", "1");
  const std::vector<uint8_t> second = ealobby::Encode("ping", "2");
  buffer.insert(buffer.end(), second.begin(), second.end());

  ealobby::Message message;
  CHECK(ealobby::TakeMessage(&buffer, &message));
  CHECK(message.command == "conn");
  CHECK(message.body == "1");
  CHECK(buffer.size() == second.size());
  CHECK(ealobby::TakeMessage(&buffer, &message));
  CHECK(message.command == "ping");
  CHECK(message.body == "2");
  CHECK(buffer.empty());
}

void TestMalformedLength() {
  // A length below the header's own size - the header alone is taken, per
  // the codec's rule for a malformed length, and the rest of the buffer waits.
  std::vector<uint8_t> buffer = MakeHeader("host", "abcd", 5);
  buffer.push_back('j');
  buffer.push_back('u');
  buffer.push_back('n');

  ealobby::Message message;
  CHECK(ealobby::TakeMessage(&buffer, &message));
  CHECK(message.command == "host");
  CHECK(message.code == "abcd");
  CHECK(message.body.empty());
  CHECK(buffer.size() == 3);
  CHECK(!ealobby::TakeMessage(&buffer, &message));
  CHECK(buffer.size() == 3);

  // Exactly a header and no body is well-formed, not malformed.
  buffer = MakeHeader("ping", "\0\0\0\0", 12);
  CHECK(ealobby::TakeMessage(&buffer, &message));
  CHECK(message.command == "ping");
  CHECK(message.body.empty());
  CHECK(buffer.empty());
}

void TestFieldsParseFormat() {
  const ealobby::Fields empty = ealobby::ParseFields(std::string(1, '\0'));
  CHECK(empty.empty());
  CHECK(ealobby::ParseFields("").empty());

  // Split on the first '=' only; a line without one is not a field; the
  // terminating NUL and any CR are not part of the value.
  const ealobby::Fields fields =
      ealobby::ParseFields("ORDER=RACE\nOPPN=Shipa_2\nNOTE=a=b\nNOEQ\nEMPTY=\r\n");
  CHECK(fields.size() == 4);
  CHECK(Value(fields, "ORDER") == "RACE");
  CHECK(Value(fields, "OPPN") == "Shipa_2");
  CHECK(Value(fields, "NOTE") == "a=b");
  CHECK(Value(fields, "EMPTY") == "");

  // Format orders by key (it walks a map) and ends the body with a NUL.
  const std::string body = ealobby::FormatFields({{"B", "2"}, {"A", "1"}});
  CHECK(body == "A=1\nB=2\n" + std::string(1, '\0'));
}

void TestFieldsRoundTrip() {
  const ealobby::Fields sent = {
      {"ORDER", "ROAD RAGE"},
      {"OPPI", "7"},
      {"OREP", "1"},
  };
  std::vector<uint8_t> wire = ealobby::Encode("@lob", sent);

  ealobby::Message message;
  CHECK(ealobby::TakeMessage(&wire, &message));
  CHECK(message.command == "@lob");
  const ealobby::Fields received = ealobby::ParseFields(message.body);
  CHECK(received == sent);
}

// Golden values from an independent FNV-1a implementation (offset basis
// 0x811c9dc5, prime 0x01000193, then the top bit cleared; the published
// vector hash("a") = 0xe40c292c bounds-checks the reference itself).
void TestPlayerId() {
  CHECK(ealobby::PlayerId("") == 18652613);         // masked 0x011c9dc5
  CHECK(ealobby::PlayerId("a") == 1678518572);      // 0xe40c292c, top bit off
  CHECK(ealobby::PlayerId("Shipa") == 278566618);
  CHECK(ealobby::PlayerId("Shipa_2") == 1949119639);
  CHECK(ealobby::PlayerId("Player One") == 290311492);
  CHECK(ealobby::PlayerId("Игрок") == 1267089889);  // UTF-8 bytes
  CHECK(ealobby::PlayerId("Shipa") != ealobby::PlayerId("Shipa_2"));

  // -1 and 0 mean "no player", so neither may come out of a name, and the
  // sign bit stays clear the client's -1 convention depends on.
  const std::string names[] = {
      "", "a", "Shipa", "Shipa_2", "x", std::string("A\0B", 3),
  };
  for (const std::string& name : names) {
    const uint32_t id = ealobby::PlayerId(name);
    CHECK(id != 0);
    CHECK((id & 0x80000000u) == 0);
  }
}

void TestPrintable() {
  CHECK(ealobby::Printable("").empty());
  CHECK(ealobby::Printable("RACE 1") == "RACE 1");
  CHECK(ealobby::Printable("a\nb") == "a|b");
  CHECK(ealobby::Printable(std::string("a\tb")) == "a\\x09b");
  CHECK(ealobby::Printable(std::string("~!")) == "~!");
  CHECK(ealobby::Printable(std::string("\x7f")) == "\\x7F");
  CHECK(ealobby::Printable(std::string("\xab\x00", 2)) == "\\xAB\\x00");
}

}  // namespace

int main() {
  TestEncodeLayout();
  TestTakeNeedsAWholeMessage();
  TestBufferOfTwoMessages();
  TestMalformedLength();
  TestFieldsParseFormat();
  TestFieldsRoundTrip();
  TestPlayerId();
  TestPrintable();
  if (failures != 0) {
    std::fprintf(stderr, "aries_test: %d check(s) failed\n", failures);
    return 1;
  }
  std::printf("aries_test: all checks passed\n");
  return 0;
}
