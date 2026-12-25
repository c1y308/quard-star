#pragma once
void sbi_set_timer(unsigned long deadline);
void sbi_send_ipi(unsigned long hart_mask);
