#include "nuno/audio_i2s.h"

#include "nuno/board_config.h"

static SAI_HandleTypeDef s_sai;
static DMA_HandleTypeDef s_dma;
static DMA_NodeTypeDef s_node; /* one node that links back to itself */
static DMA_QListTypeDef s_queue;
static AudioI2SRefill s_refill = NULL;

static bool init_sai(void) {
    __HAL_RCC_SAI2_CLK_ENABLE();
    __HAL_RCC_SAI2_FORCE_RESET();
    __HAL_RCC_SAI2_RELEASE_RESET();

    s_sai.State = HAL_SAI_STATE_RESET;
    s_sai.Instance = SAI2_Block_B;
    s_sai.Init.AudioMode = SAI_MODESLAVE_TX;
    s_sai.Init.Synchro = SAI_ASYNCHRONOUS;
    s_sai.Init.SynchroExt = SAI_SYNCEXT_DISABLE;
    s_sai.Init.MckOutput = SAI_MCK_OUTPUT_DISABLE;
    s_sai.Init.OutputDrive = SAI_OUTPUTDRIVE_DISABLE;
    s_sai.Init.NoDivider = SAI_MASTERDIVIDER_DISABLE;
    s_sai.Init.FIFOThreshold = SAI_FIFOTHRESHOLD_HF;
    s_sai.Init.AudioFrequency = SAI_AUDIO_FREQUENCY_MCKDIV;
    s_sai.Init.Mckdiv = 0u;
    s_sai.Init.MckOverSampling = SAI_MCK_OVERSAMPLING_DISABLE;
    s_sai.Init.MonoStereoMode = SAI_STEREOMODE;
    s_sai.Init.CompandingMode = SAI_NOCOMPANDING;
    s_sai.Init.TriState = SAI_OUTPUT_NOTRELEASED;
    return HAL_SAI_InitProtocol(&s_sai, SAI_I2S_STANDARD, SAI_PROTOCOL_DATASIZE_32BIT,
                                2u) == HAL_OK;
}

static bool init_dma(void) {
    __HAL_RCC_GPDMA1_CLK_ENABLE();

    DMA_NodeConfTypeDef node = {0};
    node.NodeType = DMA_GPDMA_LINEAR_NODE;
    node.Init.Request = GPDMA1_REQUEST_SAI2_B;
    node.Init.BlkHWRequest = DMA_BREQ_SINGLE_BURST;
    node.Init.Direction = DMA_MEMORY_TO_PERIPH;
    node.Init.SrcInc = DMA_SINC_INCREMENTED;
    node.Init.DestInc = DMA_DINC_FIXED;
    node.Init.SrcDataWidth = DMA_SRC_DATAWIDTH_WORD;
    node.Init.DestDataWidth = DMA_DEST_DATAWIDTH_WORD;
    node.Init.SrcBurstLength = 1u;
    node.Init.DestBurstLength = 1u;
    node.Init.TransferAllocatedPort = DMA_SRC_ALLOCATED_PORT1 | DMA_DEST_ALLOCATED_PORT0;
    node.Init.TransferEventMode = DMA_TCEM_BLOCK_TRANSFER;
    node.Init.Mode = DMA_NORMAL;
    node.DataHandlingConfig.DataExchange = DMA_EXCHANGE_NONE;
    node.DataHandlingConfig.DataAlignment = DMA_DATA_RIGHTALIGN_ZEROPADDED;
    node.TriggerConfig.TriggerPolarity = DMA_TRIG_POLARITY_MASKED;

    s_dma.Instance = GPDMA1_Channel0;
    s_dma.InitLinkedList.Priority = DMA_HIGH_PRIORITY;
    s_dma.InitLinkedList.LinkStepMode = DMA_LSM_FULL_EXECUTION;
    s_dma.InitLinkedList.LinkAllocatedPort = DMA_LINK_ALLOCATED_PORT1;
    s_dma.InitLinkedList.TransferEventMode = DMA_TCEM_BLOCK_TRANSFER;
    s_dma.InitLinkedList.LinkedListMode = DMA_LINKEDLIST_CIRCULAR;

    if (HAL_DMAEx_List_BuildNode(&node, &s_node) != HAL_OK ||
        HAL_DMAEx_List_InsertNode_Tail(&s_queue, &s_node) != HAL_OK ||
        HAL_DMAEx_List_SetCircularMode(&s_queue) != HAL_OK ||
        HAL_DMAEx_List_Init(&s_dma) != HAL_OK ||
        HAL_DMAEx_List_LinkQ(&s_dma, &s_queue) != HAL_OK) {
        return false;
    }
    __HAL_LINKDMA(&s_sai, hdmatx, s_dma);

    HAL_NVIC_SetPriority(GPDMA1_Channel0_IRQn, BOARD_IRQ_PRIORITY_AUDIO, 0u);
    HAL_NVIC_EnableIRQ(GPDMA1_Channel0_IRQn);
    return true;
}

bool AudioI2S_Init(AudioI2SRefill refill) {
    s_refill = refill;
    Board_PinAlternate(BOARD_PIN_I2S_SCLK, GPIO_AF13_SAI2, GPIO_MODE_AF_PP, GPIO_NOPULL, GPIO_SPEED_FREQ_MEDIUM);
    Board_PinAlternate(BOARD_PIN_I2S_LRCK, GPIO_AF13_SAI2, GPIO_MODE_AF_PP, GPIO_NOPULL, GPIO_SPEED_FREQ_MEDIUM);
    Board_PinAlternate(BOARD_PIN_I2S_SDATA, GPIO_AF13_SAI2, GPIO_MODE_AF_PP, GPIO_NOPULL, GPIO_SPEED_FREQ_MEDIUM);
    return init_sai() && init_dma();
}

bool AudioI2S_Start(const int32_t *ring, size_t words) {
    return HAL_SAI_Transmit_DMA(&s_sai, (uint8_t *)ring, (uint16_t)words) == HAL_OK;
}

void AudioI2S_Stop(void) {
    /* A slave SAI only stops on a frame boundary, so this fails if the DAC has
     * already stopped its clocks. A peripheral reset always works. */
    if (HAL_SAI_DMAStop(&s_sai) != HAL_OK) {
        (void)init_sai();
    }
}

void HAL_SAI_TxHalfCpltCallback(SAI_HandleTypeDef *sai) {
    (void)sai;
    s_refill(0);
}

void HAL_SAI_TxCpltCallback(SAI_HandleTypeDef *sai) {
    (void)sai;
    s_refill(1);
}

void GPDMA1_Channel0_IRQHandler(void) {
    HAL_DMA_IRQHandler(&s_dma);
}
