/*
 * What the scan runs for every reading and every round, side by side at the
 * start of the flash. The cache in front of the flash is 32 kB. Spread over
 * the image, these functions pushed each other out of it in some builds and
 * not in others, and the scan read up to 8 % slower.
 *
 * For the linker's --section-ordering-file. check_sram.py fails the build if
 * a name here is gone or lies elsewhere.
 */
.flash.text :
{
    *(.text._ZN6timing4stepEv)
    *(.text._ZN6timing12_GLOBAL__N_18onSampleEjtm)
    *(.text._ZN6timing12_GLOBAL__N_14feedEh)
    *(.text._ZN4scan4Core5cycleEm)
    *(.text._ZN4scan4Core7recheckEm)
    *(.text._ZNK4scan4Core8slotGainEi)
    *(.text._ZN12_GLOBAL__N_19ScanRadio3hopEii)
    *(.text._ZN12_GLOBAL__N_19ScanRadio7measureEPfPm)
    *(.text._ZN5radio9hopNoWaitEiPmi)
    *(.text._ZN5radio9forceGainEi)
    *(.text._ZN4dump7captureEiNS_4ModeEPxPb)
    *(.text._ZN4dump12_GLOBAL__N_18completeEi)
    *(.text._ZN4dump12_GLOBAL__N_15stockEiPx)
    *(.text._ZN4dump5wordsEv)
    *(.text._ZN2mp11PilotFilter4pushEff)

    *(.text._ZN5laprf4Core6sampleEhty)
    *(.text._ZN5laprf4Core4tickEy)
    *(.text._ZN5laprf4Core9setClientEby)
    *(.text._ZN8laprftcp5drainEPFvhE)
    *(.text._ZN8laprftcp15clientConnectedEv)
    *(.text._ZN5webui5drainERN5laprf4CoreERN6detect8DetectorEy)
    *(.text._ZN4race6activeEv)
    *(.text._ZN4race8underWayEv)

    *(.text._ZN6detect8Detector6sampleEjtyfPN5laprf10PassFinder4PassE)
    *(.text._ZN6detect8Detector12sampleManualERNS0_4SeatEtyPN5laprf10PassFinder4PassE)
    *(.text._ZN6detect8Detector12sampleFinderERNS0_4SeatEtymPN5laprf10PassFinder4PassE)
    *(.text._ZN6detect10AutoFinder6sampleEtymtRNS_5ShapeEPNS0_4HumpE)
    *(.text._ZN6detect8Detector10trackFloorERNS0_4SeatEm)
    *(.text._ZN6detect8Detector4tickEybb)
    *(.text._ZNK6detect8Detector9serializeEPh)

    *(.text.phy_rfpll_set_freq)
    *(.text.phy_write_rfpll_sdm)
    *(.text.phy_restart_cal)
    *(.text.phy_set_freq_i2c_new)
    *(.text.phy_get_vco_init_new)
    *(.text.phy_get_i2c_hostid_)
    *(.text.phy_get_i2c_read_mask_)
    *(.text.phy_freq_mem_change_5g_)
    *(.text.phy_freq_mem_data)
    *(.text.phy_wr_freq_mem)
    *(.text.phy_freq_i2c_mem_write)
    *(.text.force_rx_gain)
    *(.text.bt_rx_force)

    *(.text.log10f)
    *(.text.__ieee754_log10f)
    *(.text.__ieee754_logf)
    *(.text.lroundf)

    *(.text.xQueueReceive)
    *(.text.xStreamBufferReceive)
    *(.text.prvReadBytesFromBuffer)
    *(.text.vTaskSuspendAll)
    *(.text.xTaskResumeAll)
    *(.text.vTaskInternalSetTimeOutState)
    *(.text.xTaskCheckForTimeOut)
}
