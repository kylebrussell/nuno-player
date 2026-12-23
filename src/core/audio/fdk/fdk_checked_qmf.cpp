/*
 * Compiled in place of the AAC decoder's own FDK_qmf_domain.cpp, to add a check:
 * if memory runs out for the work space of HE-AAC, the original carries on with
 * null pointers.
 */
#define FDK_QmfDomain_Configure Unchecked_QmfDomain_Configure
#include "FDK_qmf_domain.cpp"
#undef FDK_QmfDomain_Configure

QMF_DOMAIN_ERROR FDK_QmfDomain_Configure(HANDLE_FDK_QMF_DOMAIN hqd) {
    QMF_DOMAIN_ERROR error = Unchecked_QmfDomain_Configure(hqd);
    const FDK_QMF_DOMAIN_GC *gc = &hqd->globalConf;
    if (error != QMF_DOMAIN_OK) {
        return error;
    }
    int size = 0; /* as the original calculates it, for one or two channels */
    for (int i = 0; i < gc->nQmfProcChannels; ++i) {
        size += hqd->QmfDomainIn[0].workBuf_nBands * hqd->QmfDomainIn[0].workBuf_nTimeSlots * CMPLX_MOD;
    }
    for (int i = 0; i * QMF_WB_SECTION_SIZE < size; ++i) {
        if (!gc->pWorkBuffer[i]) {
            FDK_QmfDomain_FreeMem(hqd);
            return QMF_DOMAIN_OUT_OF_MEMORY;
        }
    }
    return QMF_DOMAIN_OK;
}
