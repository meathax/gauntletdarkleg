#ifndef GDL_PCI_H
#define GDL_PCI_H
#include "gdl_guest.h"
uint64_t pci_find_range(uint64_t vendor, uint64_t device, int64_t first, int64_t last);
uint64_t pci_find_any_device_range(uint64_t vendor, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t pci_find_vendor_121a(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t pci_select_aperture_base(uint64_t selector, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t pci_no_device_value(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t pci_8014f570_address(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t pci_configure_bar(uint64_t vendor, uint64_t device, uint64_t a2,
                           uint64_t slot_output, uint64_t ordinal, uint64_t config_reg);
uint64_t pci_wait_status_mask(uint64_t record, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t pci_range_reserve(uint64_t record, uint64_t size);
uint64_t pci_alloc_a800_pool(uint64_t size, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t pci_alloc_a400_pool(uint64_t size, uint64_t a1, uint64_t a2, uint64_t a3);
uint32_t pci_find_device(uint64_t vendor, uint64_t device, uint64_t output, int64_t ordinal);
uint64_t pci_config_access(uint64_t slot, uint64_t reg, uint64_t value, uint64_t write);
uint64_t pci_config_read(uint64_t slot, uint64_t reg);
uint64_t pci_config_write(uint64_t slot, uint64_t reg, uint64_t value);
uint64_t pci_config_transfer(uint64_t write_enable, uint64_t length,
                            uint64_t slot, uint64_t byte_address);
uint64_t os_copy_wrapped_text_chunk(uint64_t destination, uint64_t source,
                                    uint64_t max_length);
uint64_t os_pci_status_poll_wait(uint64_t a0, uint64_t a1,
                                 uint64_t a2, uint64_t a3);
uint64_t os_pci_diag_context_dispatch(uint64_t a0, uint64_t a1,
                                      uint64_t a2, uint64_t a3);
uint64_t FUN_800f8444(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t os_pci_irq_state_dispatch(uint64_t a0, uint64_t a1,
                                   uint64_t a2, uint64_t a3);
uint64_t os_irq_dispatch(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t pci_irq_registered_dispatch(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t os_irq_service_pci_status90(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t os_irq_service_pci_status94_0400(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t os_irq_service_pci_status94_08000000(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t os_irq_service_pci_status98(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t os_irq_service_a4202000(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t os_irq_service_groups(uint64_t pending, uint64_t a1, uint64_t a2, uint64_t a3);
uint64_t os_exception_register_handler(uint64_t vector, uint64_t handler, uint64_t a2, uint64_t a3);
uint64_t os_exception_install_boot_handlers(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3);
#endif
