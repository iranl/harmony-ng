// The encoder reads NEC in transmission order, most significant bit first.
// Decode a full initial frame only. Auto always preserves the complete raw press.
export function necHex(raw: string) {
  if (!/^F[0-9a-f]+(?:P[0-9a-f]+S[0-9a-f]+){33}P[0-9a-f]+/i.test(raw)) return '';
  const pulses = raw
    .split(/[PS]/i)
    .slice(1, 68)
    .map((part) => parseInt(part, 16));
  const near = (n: number, want: number) => Math.abs(n - want) <= want * 0.25;
  if (!near(pulses[0], 9000) || !near(pulses[1], 4500) || !near(pulses[66], 560)) return '';
  let bits = 0;
  for (let i = 2; i < 66; i += 2) {
    const space = pulses[i + 1];
    if (!near(pulses[i], 560) || (!near(space, 560) && !near(space, 1690))) return '';
    bits = bits * 2 + Number(space > 1000);
  }
  return bits.toString(16).padStart(8, '0').toUpperCase();
}
export function compactNec(hex: string) {
  const digits = hex.trim().replace(/^0x/i, '');
  return /^[a-f0-9]{8}$/i.test(digits) ? 'G:NEC1:()(0x' + digits.toUpperCase() + ')():3' : '';
}
