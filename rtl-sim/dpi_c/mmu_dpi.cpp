// SPDX-FileCopyrightText: 2026 ECOS Team <ecos-all@ict.ac.cn>
//
// SPDX-License-Identifier: MulanPSL-2.0

#include "model/mmu/mmu.hpp"

extern "C" void mmu_req(uint8_t priv, uint8_t mpp, uint8_t mprv, uint8_t sum,
                        uint8_t mxr, uint8_t kind, uint64_t satp,
                        uint64_t vaddr, uint64_t pmpcfg0, uint64_t pmpcfg2,
                        uint64_t pmpaddr0, uint64_t pmpaddr1, uint64_t pmpaddr2,
                        uint64_t pmpaddr3, uint64_t pmpaddr4, uint64_t pmpaddr5,
                        uint64_t pmpaddr6, uint64_t pmpaddr7, uint64_t pmpaddr8,
                        uint64_t pmpaddr9, uint64_t pmpaddr10,
                        uint64_t pmpaddr11, uint64_t pmpaddr12,
                        uint64_t pmpaddr13, uint64_t pmpaddr14,
                        uint64_t pmpaddr15, uint8_t* page_fault,
                        uint8_t* access_fault, uint64_t* paddr) {
  const Mmu mmu;
  MmuReq req{};
  req.priv = priv;
  req.mpp = mpp;
  req.mprv = mprv;
  req.sum = sum;
  req.mxr = mxr;
  req.kind = kind;
  req.vaddr = vaddr;
  req.satp = satp;
  req.pmpcfg0 = pmpcfg0;
  req.pmpcfg2 = pmpcfg2;
  req.pmpaddr[0] = pmpaddr0;
  req.pmpaddr[1] = pmpaddr1;
  req.pmpaddr[2] = pmpaddr2;
  req.pmpaddr[3] = pmpaddr3;
  req.pmpaddr[4] = pmpaddr4;
  req.pmpaddr[5] = pmpaddr5;
  req.pmpaddr[6] = pmpaddr6;
  req.pmpaddr[7] = pmpaddr7;
  req.pmpaddr[8] = pmpaddr8;
  req.pmpaddr[9] = pmpaddr9;
  req.pmpaddr[10] = pmpaddr10;
  req.pmpaddr[11] = pmpaddr11;
  req.pmpaddr[12] = pmpaddr12;
  req.pmpaddr[13] = pmpaddr13;
  req.pmpaddr[14] = pmpaddr14;
  req.pmpaddr[15] = pmpaddr15;
  MmuResp resp = mmu.translate(req);
  *page_fault = resp.page_fault;
  *access_fault = resp.access_fault;
  *paddr = resp.paddr;
}

extern "C" unsigned char pmp_req(uint8_t priv, uint8_t mpp, uint8_t mprv,
                                 uint8_t len, uint8_t kind, uint64_t addr,
                                 uint64_t pmpcfg0, uint64_t pmpcfg2,
                                 uint64_t pmpaddr0, uint64_t pmpaddr1,
                                 uint64_t pmpaddr2, uint64_t pmpaddr3,
                                 uint64_t pmpaddr4, uint64_t pmpaddr5,
                                 uint64_t pmpaddr6, uint64_t pmpaddr7,
                                 uint64_t pmpaddr8, uint64_t pmpaddr9,
                                 uint64_t pmpaddr10, uint64_t pmpaddr11,
                                 uint64_t pmpaddr12, uint64_t pmpaddr13,
                                 uint64_t pmpaddr14, uint64_t pmpaddr15) {
  const Mmu mmu;
  uint64_t cfg[2] = {pmpcfg0, pmpcfg2};
  uint64_t pmpaddr[16] = {
      pmpaddr0,  pmpaddr1,  pmpaddr2,  pmpaddr3,  pmpaddr4,  pmpaddr5,
      pmpaddr6,  pmpaddr7,  pmpaddr8,  pmpaddr9,  pmpaddr10, pmpaddr11,
      pmpaddr12, pmpaddr13, pmpaddr14, pmpaddr15,
  };
  return mmu.check_pmp(priv, mpp, mprv, kind, addr, len, cfg, pmpaddr)
             ? 1
             : 0;
}
