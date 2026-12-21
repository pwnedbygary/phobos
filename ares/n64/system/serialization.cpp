static const string SerializerVersion = "v153";

auto System::serialize(bool synchronize) -> serializer {
  serializer s;

  u32  signature = SerializerSignature;
  char version[16] = {};
  char description[512] = {};
  memory::copy(&version, (const char*)SerializerVersion, SerializerVersion.size());

  s(signature);
  s(synchronize);
  s(version);
  s(description);

  serialize(s, synchronize);
  return s;
}

auto System::unserialize(serializer& s) -> bool {
  u32  signature = 0;
  bool synchronize = true;
  char version[16] = {};
  char description[512] = {};

  s(signature);
  s(synchronize);
  s(version);
  s(description);

  if(signature != SerializerSignature) return false;
  if(string{version} != SerializerVersion) return false;

  if(synchronize) power(/* reset = */ false);
  serialize(s, synchronize);
  // power(false) resets the MI to default line levels; serialize() restores the
  // saved line/mask registers and CPU pending bits independently, so rebuild the
  // CPU's combined interrupt pending line from the restored hardware state.
  mi.poll();
  cpu.forceSynchronize();
  return true;
}

auto System::serialize(serializer& s, bool synchronize) -> void {
  s(random);
  s(queue);
  s(cartridge);
  s(controllerPort1);
  s(controllerPort2);
  s(controllerPort3);
  s(controllerPort4);
  s(rdram);
  s(mi);
  s(vi);
  s(ai);
  s(pi);
  s(pif);
  s(cic);
  s(ri);
  s(si);
  s(cpu);
  s(rdp);
  s(rsp);
  s(dd);
  s(aleck64);
}
