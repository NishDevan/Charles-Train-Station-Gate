// Aturan keputusan gate sebagai fungsi MURNI (tanpa I/O) -> mudah dites di laptop.
//
//  Mode IN : tolak jika kartu masih INSIDE (belum tap OUT)
//            tolak jika saldo < minimum masuk
//            lolos  -> status = INSIDE (saldo TIDAK dipotong)
//  Mode OUT: tolak jika kartu OUTSIDE (belum tap IN)
//            tolak jika saldo < tarif
//            lolos  -> saldo dipotong tarif, status = OUTSIDE
//  Setiap perubahan menaikkan seq. MAC diisi pemanggil setelah ini (kraSign).
#pragma once
#include "kra_protocol.h"

struct KraDecision {
  KraResult result;
  KraRecord next;  // record baru (hanya bermakna jika result == KRA_OK)
};

inline KraDecision kraDecide(KraDir dir, const KraRecord& cur,
                             uint32_t minBalance, uint32_t fare) {
  KraDecision d;
  d.result = KRA_OK;
  d.next = cur;

  if (dir == KRA_DIR_IN) {
    if (cur.status != KRA_STATUS_OUTSIDE) { d.result = KRA_DENIED_ALREADY_INSIDE; return d; }
    if (cur.balance < minBalance)         { d.result = KRA_DENIED_SALDO_MIN;      return d; }
    d.next.status = KRA_STATUS_INSIDE;
    d.next.seq    = (uint16_t)(cur.seq + 1);
  } else {
    if (cur.status != KRA_STATUS_INSIDE)  { d.result = KRA_DENIED_NOT_ENTERED;    return d; }
    if (cur.balance < fare)               { d.result = KRA_DENIED_SALDO_MIN;      return d; }
    d.next.balance = cur.balance - fare;
    d.next.status  = KRA_STATUS_OUTSIDE;
    d.next.seq     = (uint16_t)(cur.seq + 1);
  }
  return d;
}
