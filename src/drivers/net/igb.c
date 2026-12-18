/**
 * @file igb.c
 * @brief Intel igb network cards (see igb.h), as Linux's igb driver.
 *
 * the driver uses one receive queue and one send queue (queue 0), with
 * the advanced descriptors. each descriptor has its own 2 KiB buffer, two
 * to a page. the receive buffers are all given to the card at the start,
 * and each is given back after its frame is handled. a send buffer is
 * free again when the card has written the descriptor back.
 *
 * the register offsets and bits are those of Linux (e1000_regs.h,
 * e1000_defines.h). queue 0 of the 82576 and of the I210/I211 is at the
 * same place, and their other differences do not touch this driver.
 */

#include "igb.h"

#include "arch/x86/cpu/io.h"
#include "common/memory.h"
#include "drivers/pci/pci.h"
#include "drivers/pci/pci_irq.h"
#include "kernel/klog/klog.h"
#include "kernel/memory/mmio.h"
#include "kernel/memory/page.h"
#include "kernel/memory/phys.h"
#include "kernel/memory/pmm.h"
#include "kernel/net/netif.h"

#define INTEL_VENDOR_ID 0x8086

#define REG_CTRL      0x00000
#define REG_STATUS    0x00008
#define REG_EECD      0x00010
#define REG_EERD      0x00014
#define REG_CTRL_EXT  0x00018
#define REG_MDIC      0x00020
#define REG_ICR       0x000C0
#define REG_IMS       0x000D0
#define REG_IMC       0x000D8
#define REG_RCTL      0x00100
#define REG_TCTL      0x00400
#define REG_EEMNGCTL  0x01010
#define REG_GPIE      0x01514
#define REG_EIMS      0x01524
#define REG_EIMC      0x01528
#define REG_EIAC      0x0152C
#define REG_EIAM      0x01530
#define REG_EICR      0x01580
#define REG_IVAR0     0x01700
#define REG_IVAR_MISC 0x01740
#define REG_RDBAL0    0x02800
#define REG_RDBAH0    0x02804
#define REG_RDLEN0    0x02808
#define REG_SRRCTL0   0x0280C
#define REG_RDH0      0x02810
#define REG_RDT0      0x02818
#define REG_RXDCTL0   0x02828
#define REG_TDBAL0    0x03800
#define REG_TDBAH0    0x03804
#define REG_TDLEN0    0x03808
#define REG_TDH0      0x03810
#define REG_TDT0      0x03818
#define REG_TXDCTL0   0x03828
#define REG_MTA       0x05200 // 128 registers
#define REG_RAL0      0x05400
#define REG_RAH0      0x05404

#define CTRL_FD                (1u << 0)
#define CTRL_GIO_MASTER_DISABLE (1u << 2)
#define CTRL_SLU               (1u << 6)
#define CTRL_FRCSPD            (1u << 11)
#define CTRL_FRCDPLX           (1u << 12)
#define CTRL_RST               (1u << 26)

#define STATUS_FD                (1u << 0)
#define STATUS_LU                (1u << 1)
#define STATUS_SPEED_SHIFT       6
#define STATUS_GIO_MASTER_ENABLE (1u << 19)

#define EECD_AUTO_RD        (1u << 9)
#define EEMNGCTL_CFG_DONE0  (1u << 18)
#define EERD_START          (1u << 0)
#define EERD_DONE           (1u << 1)
#define EERD_ADDR_SHIFT     2
#define EERD_DATA_SHIFT     16
#define CTRL_EXT_DRV_LOAD   (1u << 28)

#define MDIC_REG_SHIFT 16
#define MDIC_PHY_SHIFT 21
#define MDIC_OP_WRITE  (1u << 26)
#define MDIC_OP_READ   (2u << 26)
#define MDIC_READY     (1u << 28)
#define MDIC_ERROR     (1u << 30)
#define PHY_ADDRESS    1 // the internal PHY

#define PHY_CONTROL          0      // the MII control register
#define PHY_CONTROL_RESTART  (1u << 9)
#define PHY_CONTROL_DOWN     (1u << 11)
#define PHY_CONTROL_AUTONEG  (1u << 12)

#define ICR_TXDW   (1u << 0)
#define ICR_LSC    (1u << 2) // the link changed
#define ICR_RXDMT0 (1u << 4)
#define ICR_RXO    (1u << 6)
#define ICR_RXT0   (1u << 7)
#define ICR_CAUSES (ICR_TXDW | ICR_LSC | ICR_RXDMT0 | ICR_RXO | ICR_RXT0)

#define GPIE_NSICR     (1u << 0)
#define GPIE_MSIX_MODE (1u << 4)
#define GPIE_EIAME     (1u << 30)
#define GPIE_PBA       (1u << 31)

#define IVAR_VALID 0x80u
#define VECTOR_BIT 1u // the queues and the other causes all use vector 0

#define RCTL_EN    (1u << 1)
#define RCTL_BAM   (1u << 15) // accept broadcast frames
#define RCTL_SECRC (1u << 26) // remove the CRC

#define TCTL_EN        (1u << 1)
#define TCTL_PSP       (1u << 3) // pad short frames
#define TCTL_CT_SHIFT  4
#define TCTL_COLD_SHIFT 12
#define TCTL_RTLC      (1u << 24)

#define SRRCTL_BSIZE_1K   1u          // the buffer size, in KiB
#define SRRCTL_ADV_ONEBUF (1u << 25) // advanced descriptors, one buffer
#define SRRCTL_DROP_EN    (1u << 31)

#define QUEUE_ENABLE     (1u << 25)
#define QUEUE_THRESHOLDS ((8u << 0) | (1u << 8) | (1u << 16)) // prefetch, host, write back

// the receive descriptor, as the card writes it back
#define RX_STATUS_DD  (1u << 0)
#define RX_STATUS_EOP (1u << 1)
#define RX_ERROR_RXE  (1u << 31)

// the send descriptor: an advanced data descriptor
#define TX_DTYP_DATA      (3u << 20)
#define TX_CMD_EOP        (1u << 24)
#define TX_CMD_IFCS       (1u << 25)
#define TX_CMD_RS         (1u << 27)
#define TX_CMD_DEXT       (1u << 29)
#define TX_PAYLEN_SHIFT   14
#define TX_STATUS_DD      (1u << 0)

#define RING_SIZE   128 // descriptors in each ring: one page
#define BUFFER_SIZE 2048
#define MAX_FRAME   (ETH_MTU + 14) // without the CRC
#define IGB_MAX     2

typedef struct
{
    uint64_t address;
    uint32_t word2; // receive: 0; the card writes back the status here
    uint32_t word3; // receive: the length, written back
} __attribute__((packed)) rx_descriptor_t;

typedef struct
{
    uint64_t address;
    uint32_t command; // the length and the command bits
    uint32_t status;  // the payload length; the card writes back DD
} __attribute__((packed)) tx_descriptor_t;

typedef struct
{
    const char *model;
    volatile uint8_t *regs;
    pci_device_t *pci;
    netif_t *netif;
    volatile rx_descriptor_t *rx_ring; // the card writes the descriptors back
    volatile tx_descriptor_t *tx_ring;
    uint8_t *rx_pages[RING_SIZE / 2];
    uint8_t *tx_pages[RING_SIZE / 2];
    uint32_t rx_next;  // the next descriptor that the card fills
    uint32_t tx_next;  // the next free descriptor
    uint32_t tx_clean; // the oldest descriptor that the card can still own
    bool rx_in_frame;  // a frame longer than one buffer is being dropped
    bool link_up;
} igb_t;

static igb_t cards[IGB_MAX];
static uint32_t card_count;

static const struct
{
    uint16_t device_id;
    const char *model;
} models[] = {
    {0x10C9, "82576"},
    {0x1533, "I210"},
    {0x157B, "I210"},
    {0x1539, "I211"},
};

static uint32_t rd(const igb_t *card, uint32_t reg)
{
    return mmio_read32(card->regs + reg);
}

static void wr(igb_t *card, uint32_t reg, uint32_t value)
{
    mmio_write32(card->regs + reg, value);
}

/**
 * wait about ms milliseconds. interrupts are off during boot, so the timer
 * does not run; io_wait takes about a microsecond.
 */
static void delay_ms(uint32_t ms)
{
    for (uint32_t i = 0; i < ms * 1000u; i++)
    {
        io_wait();
    }
}

/**
 * wait until (register & mask) == value, for at most about ms milliseconds.
 * @return false after the time.
 */
static bool wait_for(igb_t *card, uint32_t reg, uint32_t mask, uint32_t value, uint32_t ms)
{
    for (uint32_t i = 0; i <= ms * 10u; i++)
    {
        if ((rd(card, reg) & mask) == value)
        {
            return true;
        }
        for (uint32_t j = 0; j < 100; j++)
        {
            io_wait();
        }
    }
    return false;
}

static bool phy_read(igb_t *card, uint32_t reg, uint16_t *value)
{
    wr(card, REG_MDIC, (reg << MDIC_REG_SHIFT) | (PHY_ADDRESS << MDIC_PHY_SHIFT) | MDIC_OP_READ);
    if (!wait_for(card, REG_MDIC, MDIC_READY, MDIC_READY, 10) ||
        (rd(card, REG_MDIC) & MDIC_ERROR))
    {
        return false;
    }
    *value = (uint16_t)rd(card, REG_MDIC);
    return true;
}

static bool phy_write(igb_t *card, uint32_t reg, uint16_t value)
{
    wr(card, REG_MDIC,
       value | (reg << MDIC_REG_SHIFT) | (PHY_ADDRESS << MDIC_PHY_SHIFT) | MDIC_OP_WRITE);
    return wait_for(card, REG_MDIC, MDIC_READY, MDIC_READY, 10) &&
           !(rd(card, REG_MDIC) & MDIC_ERROR);
}

/**
 * reset the card, as Linux's igb_reset_hw_82575: stop the DMA, then the
 * global reset, which loads the settings and the MAC address from the
 * NVM again.
 */
static bool reset(igb_t *card)
{
    wr(card, REG_CTRL, rd(card, REG_CTRL) | CTRL_GIO_MASTER_DISABLE);
    if (!wait_for(card, REG_STATUS, STATUS_GIO_MASTER_ENABLE, 0, 800))
    {
        KLOG_WARN("igb: the DMA did not stop before the reset");
    }
    wr(card, REG_IMC, 0xFFFFFFFFu);
    wr(card, REG_RCTL, 0);
    wr(card, REG_TCTL, TCTL_PSP);
    (void)rd(card, REG_STATUS);
    delay_ms(10);

    wr(card, REG_CTRL, rd(card, REG_CTRL) | CTRL_RST);
    delay_ms(2);
    if (!wait_for(card, REG_CTRL, CTRL_RST, 0, 100))
    {
        return false;
    }
    // the load from the NVM: the 82576 reports it in EECD, the I210 and
    // I211 in EEMNGCTL. as for Linux, no report is not an error (QEMU
    // gives none)
    if (!wait_for(card, REG_EECD, EECD_AUTO_RD, EECD_AUTO_RD, 10) &&
        !wait_for(card, REG_EEMNGCTL, EEMNGCTL_CFG_DONE0, EEMNGCTL_CFG_DONE0, 10))
    {
        KLOG_DEBUG("igb: the NVM load did not report that it finished");
    }
    wr(card, REG_IMC, 0xFFFFFFFFu);
    wr(card, REG_EIMC, 0xFFFFFFFFu);
    (void)rd(card, REG_ICR);
    (void)rd(card, REG_EICR);
    return true;
}

/**
 * the MAC address: the reset puts it in receive address 0. if that is
 * empty, read it from the EEPROM (the 82576; the I211 has no EEPROM).
 */
static bool read_mac(igb_t *card, uint8_t mac[ETH_ADDR_LEN])
{
    uint32_t low = rd(card, REG_RAL0);
    uint32_t high = rd(card, REG_RAH0);
    if (low == 0 && (high & 0xFFFF) == 0)
    {
        for (uint32_t word = 0; word < 3; word++)
        {
            wr(card, REG_EERD, (word << EERD_ADDR_SHIFT) | EERD_START);
            if (!wait_for(card, REG_EERD, EERD_DONE, EERD_DONE, 10))
            {
                return false;
            }
            uint32_t data = rd(card, REG_EERD) >> EERD_DATA_SHIFT;
            if (word < 2)
            {
                low |= data << (16 * word);
            }
            else
            {
                high = data;
            }
        }
    }
    for (uint32_t i = 0; i < 4; i++)
    {
        mac[i] = (uint8_t)(low >> (8 * i));
    }
    mac[4] = (uint8_t)high;
    mac[5] = (uint8_t)(high >> 8);
    if (!(mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) || (mac[0] & 1))
    {
        return false;
    }
    // receive address 0 is the filter for our unicast frames
    wr(card, REG_RAL0, low);
    wr(card, REG_RAH0, (high & 0xFFFF) | (1u << 31));
    return true;
}

static uint8_t *rx_buffer(igb_t *card, uint32_t index)
{
    return card->rx_pages[index / 2] + (index % 2) * BUFFER_SIZE;
}

static uint8_t *tx_buffer(igb_t *card, uint32_t index)
{
    return card->tx_pages[index / 2] + (index % 2) * BUFFER_SIZE;
}

static bool alloc_pages(uint8_t **pages, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++)
    {
        pages[i] = pmm_alloc_page();
        if (!pages[i])
        {
            return false;
        }
        memset(pages[i], 0, PAGE_SIZE);
    }
    return true;
}

static void give_rx(igb_t *card, uint32_t index)
{
    volatile rx_descriptor_t *d = &card->rx_ring[index];
    d->address = virt_to_phys(rx_buffer(card, index));
    d->word2 = 0;
    d->word3 = 0;
}

static bool setup_rings(igb_t *card)
{
    card->rx_ring = pmm_alloc_page();
    card->tx_ring = pmm_alloc_page();
    if (!card->rx_ring || !card->tx_ring || !alloc_pages(card->rx_pages, RING_SIZE / 2) ||
        !alloc_pages(card->tx_pages, RING_SIZE / 2))
    {
        return false;
    }
    memset((void *)card->rx_ring, 0, PAGE_SIZE);
    memset((void *)card->tx_ring, 0, PAGE_SIZE);

    // receive: 2 KiB buffers, drop a frame when no descriptor is free
    for (uint32_t i = 0; i < RING_SIZE; i++)
    {
        give_rx(card, i);
    }
    uint64_t rx = virt_to_phys((const void *)card->rx_ring);
    wr(card, REG_RXDCTL0, 0);
    wr(card, REG_RDBAL0, (uint32_t)rx);
    wr(card, REG_RDBAH0, (uint32_t)(rx >> 32));
    wr(card, REG_RDLEN0, RING_SIZE * sizeof(rx_descriptor_t));
    wr(card, REG_RDH0, 0);
    wr(card, REG_RDT0, 0);
    wr(card, REG_SRRCTL0, (BUFFER_SIZE / 1024) * SRRCTL_BSIZE_1K | SRRCTL_ADV_ONEBUF |
                              SRRCTL_DROP_EN);
    wr(card, REG_RXDCTL0, QUEUE_ENABLE | QUEUE_THRESHOLDS);
    if (!wait_for(card, REG_RXDCTL0, QUEUE_ENABLE, QUEUE_ENABLE, 10))
    {
        return false;
    }
    // the card owns the descriptors from the head up to the one before
    // the tail
    wr(card, REG_RDT0, RING_SIZE - 1);
    card->rx_next = 0;

    uint64_t tx = virt_to_phys((const void *)card->tx_ring);
    wr(card, REG_TXDCTL0, 0);
    wr(card, REG_TDBAL0, (uint32_t)tx);
    wr(card, REG_TDBAH0, (uint32_t)(tx >> 32));
    wr(card, REG_TDLEN0, RING_SIZE * sizeof(tx_descriptor_t));
    wr(card, REG_TDH0, 0);
    wr(card, REG_TDT0, 0);
    wr(card, REG_TXDCTL0, QUEUE_ENABLE | QUEUE_THRESHOLDS);
    if (!wait_for(card, REG_TXDCTL0, QUEUE_ENABLE, QUEUE_ENABLE, 10))
    {
        return false;
    }
    card->tx_next = 0;
    card->tx_clean = 0;

    // no multicast groups; broadcast frames and our own address only
    for (uint32_t i = 0; i < 128; i++)
    {
        wr(card, REG_MTA + i * 4, 0);
    }
    wr(card, REG_TCTL, TCTL_EN | TCTL_PSP | TCTL_RTLC | (15u << TCTL_CT_SHIFT) |
                           (0x3Fu << TCTL_COLD_SHIFT));
    wr(card, REG_RCTL, RCTL_EN | RCTL_BAM | RCTL_SECRC);
    return true;
}

/**
 * the link: let the MAC follow the speed that the PHY negotiates, and
 * power up the PHY (Linux's igb_power_up_phy_copper).
 */
static void start_link(igb_t *card)
{
    uint32_t ctrl = rd(card, REG_CTRL);
    ctrl &= ~(CTRL_FRCSPD | CTRL_FRCDPLX);
    wr(card, REG_CTRL, ctrl | CTRL_SLU);

    uint16_t control;
    if (!phy_read(card, PHY_CONTROL, &control))
    {
        KLOG_WARN("igb: the PHY does not answer");
        return;
    }
    control &= (uint16_t)~PHY_CONTROL_DOWN;
    control |= PHY_CONTROL_AUTONEG | PHY_CONTROL_RESTART;
    if (!phy_write(card, PHY_CONTROL, control))
    {
        KLOG_WARN("igb: the PHY does not answer");
    }
}

/**
 * report a change of the link (net_lock held, or during the set-up).
 */
static void check_link(igb_t *card)
{
    uint32_t status = rd(card, REG_STATUS);
    bool up = (status & STATUS_LU) != 0;
    if (up == card->link_up)
    {
        return;
    }
    card->link_up = up;
    if (!up)
    {
        KLOG_INFO("igb: %s: link down", card->netif->name);
        return;
    }
    static const uint32_t speeds[] = {10, 100, 1000, 1000};
    KLOG_INFO("igb: %s: link up, %u Mb/s, %s duplex", card->netif->name,
              speeds[(status >> STATUS_SPEED_SHIFT) & 3], status & STATUS_FD ? "full" : "half");
}

/**
 * handle the received frames and give their buffers back (net_lock held).
 */
static void receive_all(igb_t *card)
{
    uint32_t last = RING_SIZE;
    for (;;)
    {
        volatile rx_descriptor_t *d = &card->rx_ring[card->rx_next];
        uint32_t status = d->word2;
        if (!(status & RX_STATUS_DD))
        {
            break;
        }
        uint32_t length = d->word3 & 0xFFFF;
        bool end = (status & RX_STATUS_EOP) != 0;
        if (card->rx_in_frame || !end || (status & RX_ERROR_RXE) || length == 0 ||
            length > BUFFER_SIZE)
        {
            card->netif->rx_dropped++;
        }
        else
        {
            netif_receive(card->netif, rx_buffer(card, card->rx_next), length);
        }
        // the rest of a frame that did not fit in one buffer is dropped too
        card->rx_in_frame = !end;
        give_rx(card, card->rx_next);
        last = card->rx_next;
        card->rx_next = (card->rx_next + 1) % RING_SIZE;
    }
    if (last != RING_SIZE)
    {
        wr(card, REG_RDT0, last);
    }
}

/** take back the send descriptors that the card is done with (net_lock held). */
static void reclaim_send(igb_t *card)
{
    while (card->tx_clean != card->tx_next &&
           (card->tx_ring[card->tx_clean].status & TX_STATUS_DD))
    {
        card->tx_clean = (card->tx_clean + 1) % RING_SIZE;
    }
}

static bool igb_send(netif_t *netif, const void *frame, uint32_t length)
{
    igb_t *card = netif->driver;
    if (length > MAX_FRAME || length > BUFFER_SIZE)
    {
        return false;
    }
    // one descriptor stays empty, so a full ring differs from an empty one
    uint32_t next = (card->tx_next + 1) % RING_SIZE;
    if (next == card->tx_clean)
    {
        reclaim_send(card);
        if (next == card->tx_clean)
        {
            return false;
        }
    }
    uint8_t *buffer = tx_buffer(card, card->tx_next);
    memcpy(buffer, frame, length);
    volatile tx_descriptor_t *d = &card->tx_ring[card->tx_next];
    d->address = virt_to_phys(buffer);
    d->command = length | TX_DTYP_DATA | TX_CMD_EOP | TX_CMD_IFCS | TX_CMD_RS | TX_CMD_DEXT;
    d->status = length << TX_PAYLEN_SHIFT;
    card->tx_next = next;
    // the descriptor must be in memory before the card sees the new tail
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    wr(card, REG_TDT0, next);
    return true;
}

static void igb_interrupt(void *context)
{
    igb_t *card = context;
    // reading the causes clears them
    uint32_t causes = rd(card, REG_ICR);
    uint32_t extended = rd(card, REG_EICR);
    if (!causes && !extended && card->pci->msix_offset == 0)
    {
        return; // a shared line, not this card
    }
    uint32_t flags = net_lock();
    if (causes & ICR_LSC)
    {
        check_link(card);
    }
    receive_all(card);
    reclaim_send(card);
    net_unlock(flags);
}

/**
 * send the causes to the interrupt: the receive and the send queue and the
 * other causes (the link) all to MSI-X vector 0. without MSI-X the card
 * uses the causes in ICR.
 */
static void enable_interrupts(igb_t *card, pci_irq_mode_t mode)
{
    wr(card, REG_IVAR0, (IVAR_VALID | 0) | ((IVAR_VALID | 0) << 8));
    if (mode == PCI_IRQ_MSIX)
    {
        wr(card, REG_GPIE, GPIE_NSICR | GPIE_MSIX_MODE | GPIE_EIAME | GPIE_PBA);
        wr(card, REG_IVAR_MISC, (IVAR_VALID | 0) << 8);
        wr(card, REG_EIAC, VECTOR_BIT);
        wr(card, REG_EIAM, VECTOR_BIT);
        wr(card, REG_EIMS, VECTOR_BIT);
        wr(card, REG_IMS, ICR_LSC);
    }
    else
    {
        wr(card, REG_GPIE, 0);
        wr(card, REG_EIMS, VECTOR_BIT);
        wr(card, REG_IMS, ICR_CAUSES);
    }
}

static const char *find_model(const pci_device_t *pci)
{
    if (pci->vendor_id != INTEL_VENDOR_ID)
    {
        return NULL;
    }
    for (uint32_t i = 0; i < sizeof(models) / sizeof(models[0]); i++)
    {
        if (models[i].device_id == pci->device_id)
        {
            return models[i].model;
        }
    }
    return NULL;
}

static bool start_card(igb_t *card)
{
    pci_device_t *pci = card->pci;
    pci_bar_t *bar = &pci->bars[0];
    if (bar->base == 0 || bar->is_io || (sizeof(phys_addr_t) < 8 && (bar->base >> 32) != 0))
    {
        return false;
    }
    card->regs = ioremap_nocache((phys_addr_t)bar->base, 0x20000);
    if (!card->regs)
    {
        return false;
    }
    pci_enable_bus_master(pci);

    uint8_t mac[ETH_ADDR_LEN];
    if (!reset(card))
    {
        KLOG_WARN("igb: the reset did not finish");
        return false;
    }
    if (!read_mac(card, mac))
    {
        KLOG_WARN("igb: no MAC address");
        return false;
    }
    wr(card, REG_CTRL_EXT, rd(card, REG_CTRL_EXT) | CTRL_EXT_DRV_LOAD);
    if (!setup_rings(card))
    {
        KLOG_WARN("igb: the rings cannot be set up");
        return false;
    }

    pci_irq_mode_t mode = pci_irq_attach(pci, igb_interrupt, card, "igb");
    if (mode == PCI_IRQ_NONE)
    {
        KLOG_WARN("igb: no interrupt");
        return false;
    }
    card->netif = netif_register("eth", mac, ETH_MTU, igb_send, card);
    if (!card->netif)
    {
        return false;
    }
    start_link(card);
    enable_interrupts(card, mode);

    KLOG_INFO("igb: %s %s %02x:%02x:%02x:%02x:%02x:%02x (%s)", card->model, card->netif->name,
              mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], pci_irq_mode_name(mode));
    check_link(card);
    return true;
}

uint32_t igb_init(void)
{
    for (uint32_t i = 0; i < pci_device_count() && card_count < IGB_MAX; i++)
    {
        pci_device_t *pci = pci_device_at(i);
        const char *model = find_model(pci);
        if (!model)
        {
            continue;
        }
        igb_t *card = &cards[card_count];
        memset(card, 0, sizeof(*card));
        card->pci = pci;
        card->model = model;
        if (start_card(card))
        {
            card_count++;
        }
    }
    return card_count;
}
