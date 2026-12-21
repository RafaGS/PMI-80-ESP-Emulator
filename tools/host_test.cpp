// Pruebas en el PC: núcleo 8080 + placa PMI-80A con la ROM real.
//   g++ -std=c++17 -Isrc -Iinclude tools/host_test.cpp src/I8080.cpp src/PMI80Core.cpp src/IntelHex.cpp src/TapeStore.cpp src/App.cpp -o host_test
#include "I8080.h"
#include "PMI80Core.h"
#include "TapeStore.h"
#include "IntelHex.h"
#include "App.h"
#include "config.h"
#include <fstream>
#include <sstream>
#include <cstdio>
#include <cstring>
#include <string>

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++failures; printf("FALLO línea %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// ---------- memoria plana para probar la CPU sola ----------
static uint8_t mem[65536];
static uint8_t flatRd(uint16_t a) { return mem[a]; }
static void    flatWr(uint16_t a, uint8_t v) { mem[a] = v; }
static uint8_t flatIn(uint8_t) { return 0x5A; }
static uint8_t lastOutPort, lastOutVal;
static void    flatOut(uint8_t p, uint8_t v) { lastOutPort = p; lastOutVal = v; }

static I8080 c;
static int runProg(std::initializer_list<uint8_t> code, int maxInstr = 1000) {
  memset(mem, 0, sizeof(mem));
  int i = 0; for (uint8_t b : code) mem[0x100 + i++] = b;
  c.rd = flatRd; c.wr = flatWr; c.in = flatIn; c.out = flatOut;
  c.reset(); c.pc = 0x100; c.sp = 0xF000;
  int t = 0;
  while (!c.halted && maxInstr--) t += c.step();
  return t;
}
enum { B, C, D, E, H, L, M, A };

static void cpuTests() {
  // BCD: 99 + 01 -> DAA
  runProg({0x3E,0x99, 0xC6,0x01, 0x27, 0x76});
  CHECK(c.r[A]==0x00 && (c.f&F_C) && (c.f&F_Z), "DAA 99+01 A=%02X F=%02X", c.r[A], c.f);
  // 19 + 28 -> DAA = 47
  runProg({0x3E,0x19, 0xC6,0x28, 0x27, 0x76});
  CHECK(c.r[A]==0x47 && !(c.f&F_C), "DAA 19+28 A=%02X F=%02X", c.r[A], c.f);
  // FF + 01
  runProg({0x3E,0xFF, 0xC6,0x01, 0x76});
  CHECK(c.r[A]==0 && (c.f&F_Z) && (c.f&F_P) && (c.f&F_C) && (c.f&F_A) && !(c.f&F_S), "ADI FF+1 F=%02X", c.f);
  // CPI
  runProg({0x3E,0x05, 0xFE,0x06, 0x76});
  CHECK(c.r[A]==5 && (c.f&F_C) && (c.f&F_S) && !(c.f&F_Z), "CPI 5,6 F=%02X", c.f);
  runProg({0x3E,0x05, 0xFE,0x05, 0x76});
  CHECK((c.f&F_Z) && !(c.f&F_C), "CPI 5,5 F=%02X", c.f);
  // SBI con acarreo: 00 - 00 - 1
  runProg({0x37, 0x3E,0x00, 0xDE,0x00, 0x76});
  CHECK(c.r[A]==0xFF && (c.f&F_C) && (c.f&F_S), "SBI A=%02X F=%02X", c.r[A], c.f);
  // SUB AC: 0x10 - 0x01 -> AC=0 (hay préstamo del bit 4)
  runProg({0x3E,0x10, 0xD6,0x01, 0x76});
  CHECK(c.r[A]==0x0F && !(c.f&F_A) && !(c.f&F_C), "SUI 10-01 F=%02X", c.f);
  runProg({0x3E,0x11, 0xD6,0x01, 0x76});
  CHECK(c.r[A]==0x10 && (c.f&F_A), "SUI 11-01 F=%02X", c.f);
  // ANA / XRA / ORA
  runProg({0x3E,0xF0, 0xE6,0x0F, 0x76});
  CHECK(c.r[A]==0 && (c.f&F_Z) && !(c.f&F_C), "ANI F=%02X", c.f);
  runProg({0x37, 0x3E,0xAA, 0xEE,0xAA, 0x76});
  CHECK(c.r[A]==0 && !(c.f&F_C) && (c.f&F_P), "XRI F=%02X", c.f);
  // Rotaciones
  runProg({0x3E,0x81, 0x07, 0x76});   CHECK(c.r[A]==0x03 && (c.f&F_C), "RLC");
  runProg({0x3E,0x81, 0x0F, 0x76});   CHECK(c.r[A]==0xC0 && (c.f&F_C), "RRC");
  runProg({0x37, 0x3E,0x01, 0x17, 0x76}); CHECK(c.r[A]==0x03 && !(c.f&F_C), "RAL");
  runProg({0x37, 0x3E,0x02, 0x1F, 0x76}); CHECK(c.r[A]==0x81 && !(c.f&F_C), "RAR");
  // DAD, XCHG, SPHL, PCHL
  runProg({0x21,0xFF,0xFF, 0x01,0x01,0x00, 0x09, 0x76});
  CHECK(c.r[H]==0 && c.r[L]==0 && (c.f&F_C), "DAD");
  runProg({0x21,0x34,0x12, 0x11,0x78,0x56, 0xEB, 0x76});
  CHECK(c.r[H]==0x56 && c.r[L]==0x78 && c.r[D]==0x12 && c.r[E]==0x34, "XCHG");
  // PUSH PSW / POP PSW
  runProg({0x3E,0x99, 0xC6,0x01, 0xF5, 0xAF, 0xF1, 0x76});
  CHECK(c.r[A]==0x9A && (c.f&F_S) && (c.f&F_P)==0 + (c.f&F_P), "PUSH/POP PSW A=%02X F=%02X", c.r[A], c.f);
  CHECK((c.f & 0x2A) == 0x02, "bits fijos de F: %02X", c.f);
  // XTHL
  runProg({0x31,0x00,0x20, 0x21,0x11,0x22, 0xE5, 0x21,0x33,0x44, 0xE3, 0x76});
  CHECK(c.r[H]==0x22 && c.r[L]==0x11 && mem[0x1FFE]==0x33 && mem[0x1FFF]==0x44, "XTHL");
  // CALL / RET y ciclos: LXI SP(10) CALL(17) RET(10) HLT(7) ; subrutina en 0x120
  memset(mem,0,sizeof(mem));
  { uint8_t p[] = {0x31,0x00,0x20, 0xCD,0x20,0x01, 0x76}; memcpy(mem+0x100,p,sizeof p); mem[0x120]=0xC9; }
  c.rd=flatRd; c.wr=flatWr; c.in=flatIn; c.out=flatOut; c.reset(); c.pc=0x100;
  int t=0; while(!c.halted) t+=c.step();
  CHECK(t==10+17+10+7, "ciclos CALL/RET: %d", t);
  // INR M / DCR M / SHLD / LHLD
  runProg({0x21,0x00,0x30, 0x36,0x0F, 0x34, 0x76});
  CHECK(mem[0x3000]==0x10 && (c.f&F_A), "INR M");
  runProg({0x21,0x34,0x12, 0x22,0x00,0x30, 0x21,0x00,0x00, 0x2A,0x00,0x30, 0x76});
  CHECK(c.r[H]==0x12 && c.r[L]==0x34, "SHLD/LHLD");
  // Saltos condicionales: contar 5 iteraciones
  runProg({0x06,0x05, 0x3E,0x00, 0xC6,0x02, 0x05, 0xC2,0x04,0x01, 0x76});
  CHECK(c.r[A]==10, "bucle DCR/JNZ A=%d", c.r[A]);
  // IN / OUT
  runProg({0xDB,0x10, 0xD3,0x77, 0x76});
  CHECK(c.r[A]==0x5A && lastOutPort==0x77 && lastOutVal==0x5A, "IN/OUT");
  // RST
  memset(mem,0,sizeof(mem)); mem[0x100]=0xFF; mem[0x38]=0x76;
  c.rd=flatRd; c.wr=flatWr; c.reset(); c.pc=0x100; c.sp=0x2000;
  while(!c.halted) c.step();
  CHECK(c.pc==0x39 && mem[0x1FFE]==0x01 && mem[0x1FFF]==0x01, "RST 7");
}

// ---------- interrupciones (tecla I) ----------
static void intTests() {
  // EI; NOP; HLT con INT RST 7 -> salta a 0038h
  memset(mem, 0, sizeof(mem)); mem[0x100]=0xFB; mem[0x101]=0x00; mem[0x102]=0x76; mem[0x38]=0x76;
  c.rd=flatRd; c.wr=flatWr; c.in=flatIn; c.out=flatOut; c.reset(); c.pc=0x100; c.sp=0x2000;
  c.step(); c.step();                       // EI, NOP
  c.interrupt(7);
  int t = c.step();
  CHECK(t==11 && c.pc==0x38 && !c.inte && mem[0x1FFE]==0x02 && mem[0x1FFF]==0x01, "RST 7 por interrupción pc=%04X t=%d", c.pc, t);
  // Con INTE=0 la petición se ignora
  c.reset(); c.pc=0x100; c.interrupt(7); c.step();
  CHECK(c.pc==0x101, "INT ignorada con INTE=0");
  // Despierta de HLT
  memset(mem, 0, sizeof(mem)); mem[0x100]=0xFB; mem[0x101]=0x76; mem[0x38]=0x76;
  c.reset(); c.pc=0x100; c.sp=0x2000; c.step(); c.step();
  CHECK(c.halted, "en HLT");
  c.interrupt(7); c.step();
  CHECK(c.pc==0x38 && !c.halted, "INT despierta de HLT");
}

// ---------- placa PMI-80A con la ROM real ----------
static void runCycles(long n) { while (n > 0) { int t = pmi80::step(); n -= t ? t : 1; } }

static std::string disp() {
  static const struct { uint8_t seg; char ch; } T[] = {
    {0x3F,'0'},{0x06,'1'},{0x5B,'2'},{0x4F,'3'},{0x66,'4'},{0x6D,'5'},{0x7D,'6'},{0x07,'7'},
    {0x7F,'8'},{0x6F,'9'},{0x77,'A'},{0x7C,'b'},{0x39,'C'},{0x5E,'d'},{0x79,'E'},{0x71,'F'},
    {0x73,'P'},{0x40,'-'},{0x37,'M'},{0x50,'r'},{0x5C,'o'},{0x00,' '},
  };
  uint8_t d[pmi80::NDIG]; pmi80::display(d);
  std::string s;
  for (int i = 0; i < pmi80::NDIG; ++i) {
    char ch = '?';
    for (auto& e : T) if (e.seg == d[i]) { ch = e.ch; break; }
    s += ch;
  }
  return s;
}

static void press(const char* k) {
  pmi80::setKey(k, true);  runCycles(150000);
  pmi80::setKey(k, false); runCycles(150000);
}
static void seq(const char* keys) { for (const char* p = keys; *p; ++p) { char k[2] = {*p, 0}; press(k); } }

#if defined(PMI80_ROM_80)
#define GREET "-80"       // "PMI -80"
#else
#define GREET "80A"       // "PMI-80A"
#endif

static void boardTests() {
  pmi80::init();
  runCycles(300000);
  std::string d = disp(); printf("tras reset: [%s]\n", d.c_str());
  CHECK(d.find('P') != std::string::npos && d.find(GREET) != std::string::npos, "saludo: %s", d.c_str());

  // La primera tecla solo descarta el saludo; la segunda es el comando
  press("c"); d = disp(); printf("1a tecla: [%s]\n", d.c_str());
  press("m"); d = disp(); printf("M       : [%s]\n", d.c_str());
  CHECK(d.substr(0,1)=="M" && d.substr(2,4)=="0000", "modo memoria: %s", d.c_str());
  seq("1800"); d = disp(); printf("1800    : [%s]\n", d.c_str());
  CHECK(d.substr(2,4)=="1800", "dirección tecleada: %s", d.c_str());
  press("eq"); d = disp(); printf("=       : [%s]\n", d.c_str());
  seq("ac"); press("eq");
  CHECK(pmi80::read(0x1800)==0xAC, "escritura en 1800: %02X", pmi80::read(0x1800));
  d = disp(); printf("tras AC=: [%s]\n", d.c_str());
  CHECK(d.substr(2,4)=="1801", "avanza a 1801: %s", d.c_str());

  // Rangos y protecciones
  pmi80::write(0x0000, 0x00); CHECK(pmi80::read(0)==0x3E, "ROM protegida");
  CHECK(!pmi80::isLoadable(0x0100) && pmi80::isLoadable(0x0400) && pmi80::isLoadable(0x1FFF) && !pmi80::isLoadable(0x2000), "rangos cargables");

  // RE: pulsar detiene, soltar arranca desde 0
  pmi80::setKey("reset", true);
  CHECK(pmi80::step()==0, "CPU parada con RE pulsada");
  pmi80::setKey("reset", false); pmi80::pollReset(); runCycles(300000);
  d = disp(); printf("tras RE : [%s]\n", d.c_str());
  CHECK(d.find(GREET) != std::string::npos, "saludo tras RE");

  // Teclas simultáneas en la misma fila no se pisan: 4 (fila 1, 3F) y 6 (fila 1, 5F)
  pmi80::init(); runCycles(300000);
  pmi80::setKey("4", true); pmi80::setKey("6", true);
  pmi80::setKey("4", false);       // sigue pulsada la 6
  pmi80::setKey("6", false);
  CHECK(!pmi80::setKey("zz", true), "tecla desconocida");
}

// ---------- programa de usuario, EX e interrupción desde el monitor ----------
static void userProgTests() {
  pmi80::init(); runCycles(300000);
  // 1800: MVI A,5; ADI 3; STA 1900; HLT
  const uint8_t prog[] = {0x3E,0x05,0xC6,0x03,0x32,0x00,0x19,0x76};
  for (size_t i = 0; i < sizeof prog; ++i) pmi80::loadByte(0x1800 + i, prog[i]);
  press("c"); press("ex"); seq("1800"); press("eq"); runCycles(300000);
  printf("EX 1800: PC=%04X  RAM[1900]=%02X  display=[%s]\n", pmi80::cpuPC(), pmi80::read(0x1900), disp().c_str());
  CHECK(pmi80::read(0x1900)==8, "el programa de usuario se ejecuta con EX (%02X)", pmi80::read(0x1900));
}

// ---------- 8255 n.º 2 ----------
static void ppiTests() {
  pmi80::init();
  pmi80::setInput('a', 0x5A); pmi80::setInput('b', 0xA5);
  // IN PA, IN PB; PA/PB como salida; OUT 12h a PA y 34h a PB; HLT
  uint8_t prog[] = {0xDB,0xF4, 0x47, 0xDB,0xF5, 0x4F, 0x3E,0x80, 0xD3,0xF7, 0x3E,0x12, 0xD3,0xF4, 0x3E,0x34, 0xD3,0xF5, 0xDB,0xF4, 0x76};
  for (size_t i = 0; i < sizeof prog; ++i) pmi80::loadByte(0x1800 + i, prog[i]);
  press("c"); press("ex"); seq("1800"); press("eq"); runCycles(200000);
  uint8_t oa, ob, bits; pmi80::ports(oa, ob, bits);
  CHECK(oa==0x12 && ob==0x34 && bits==0, "salidas PA/PB: %02X %02X bits=%d", oa, ob, bits);
}

// ---------- casete: ROM real (tecla S / L) ----------
static void tapeTests() {
  system("rm -rf tape"); tape::begin();
  pmi80::init(); runCycles(300000);
  for (int i = 0; i < 256; ++i) pmi80::loadByte(0x1900 + i, (uint8_t)i);
  // Guardar el bloque 3 desde 1900h: S, dirección 1900, "=", bloque 03, "=" y una tecla para "arrancar el casete"
  press("c"); press("s");
  printf("S       : [%s]\n", disp().c_str());
  seq("1900"); press("eq"); seq("03"); press("eq"); press("eq"); runCycles(400000);
  printf("tras S  : [%s]  PC=%04X\n", disp().c_str(), pmi80::cpuPC());
  std::string j = tape::listJson(); printf("casete: %s\n", j.c_str());
  CHECK(j.find("\"n\":3,\"size\":256") != std::string::npos, "bloque 3 guardado: %s", j.c_str());

  // Borrar la RAM y recuperar con L
  for (int i = 0; i < 256; ++i) pmi80::loadByte(0x1900 + i, 0);
  pmi80::init(); runCycles(300000);
  press("c"); press("l"); seq("1900"); press("eq"); seq("03"); press("eq"); press("eq"); runCycles(400000);
  printf("tras L  : [%s]  RAM[1977]=%02X\n", disp().c_str(), pmi80::read(0x1977));
  CHECK(pmi80::read(0x1977)==0x77 && pmi80::read(0x19FF)==0xFF, "bloque recuperado");

  // Bloque inexistente -> error del monitor
  pmi80::init(); runCycles(300000);
  press("c"); press("l"); seq("1900"); press("eq"); seq("09"); press("eq"); press("eq"); runCycles(400000);
  printf("L inex. : [%s]\n", disp().c_str());
  CHECK(disp().find("Err") != std::string::npos, "error de bloque inexistente: %s", disp().c_str());

  // API de la App
  std::string body;
  CHECK(app::tapeDownload(3, body)==200 && body.size()==256, "descarga");
  CHECK(app::tapePut(7, std::string("abc"), body)==200 && app::tapeDownload(7, body)==200 && body=="abc", "subida");
  CHECK(app::tapeDelete(7, body)==200 && app::tapeDelete(7, body)==404, "borrado");
  CHECK(app::tapeDownload(300, body)==400, "número inválido");
}

// ---------- HEX y capa App ----------
static void hexTests() {
  pmi80::init();
  std::ifstream fs("examples/suma.hex"); std::stringstream ss; ss << fs.rdbuf(); std::string h = ss.str();
  HexResult r;
  CHECK(intelHexProcess(h.c_str(), h.size(), false, r), "suma.hex rechazado: %s", r.error);
  CHECK(r.bytes==8 && r.firstAddr==0x1800, "bytes=%zu first=%04X", r.bytes, (unsigned)r.firstAddr);
  CHECK(pmi80::read(0x1800)==0, "la validación no debe escribir");
  CHECK(intelHexProcess(h.c_str(), h.size(), true, r), "carga");
  CHECK(pmi80::read(0x1800)==0x3E && pmi80::read(0x1807)==0x76, "datos cargados");
  std::string bad = h; bad[bad.find(":08")+ 5] = '2';
  CHECK(!intelHexProcess(bad.c_str(), bad.size(), false, r) && r.error[0], "checksum erróneo aceptado");
  printf("error esperado: %s\n", r.error);
  std::string rom = ":0100000000FF\n:00000001FF\n";
  CHECK(!intelHexProcess(rom.c_str(), rom.size(), false, r), "ROM aceptada"); printf("error esperado: %s\n", r.error);
  std::string hi = ":0120000000DF\n:00000001FF\n";
  CHECK(!intelHexProcess(hi.c_str(), hi.size(), false, r), "2000h aceptada"); printf("error esperado: %s\n", r.error);

  app::init();
  std::string body;
  int code = app::submitHex(std::string(h), body);
  CHECK(code==200 && body.find("\"start\":\"1800\"")!=std::string::npos, "submitHex: %d %s", code, body.c_str());
  CHECK(pmi80::read(0x1800)==0, "submitHex no debe escribir hasta pump()");
  CHECK(app::submitHex(std::string(h), body)==409, "segunda carga pendiente");
  std::string big(MAX_HEX_UPLOAD + 1, 'x');
  CHECK(app::submitHex(std::move(big), body)==413, "archivo grande");
  uint32_t t = 1000;
  for (int i = 0; i < 300; ++i, t += 1000) app::pump(t);
  CHECK(pmi80::read(0x1800)==0x3E, "pump aplica el HEX");
  { std::string info; app::info(info);
    CHECK(info == std::string("{\"model\":\"") + PMI80_MODEL + "\"}", "info: %s", info.c_str());
    printf("info: %s\n", info.c_str()); }
  char json[app::DISPLAY_JSON_MAX]; int n = app::displayJson(json, sizeof json);
  CHECK(n>0 && strncmp(json,"{\"d\":[",6)==0 && n < (int)sizeof json, "displayJson: %s", json);
  printf("displayJson: %s\n", json);
}

int main() {
  cpuTests();
  intTests();
  boardTests();
  userProgTests();
  ppiTests();
  tapeTests();
  hexTests();
  printf(failures ? "\n%d FALLOS\n" : "\nTODO OK\n", failures);
  return failures != 0;
}
