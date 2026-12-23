#pragma once
// ACPI, read only: the tables in which the PC describes hardware that is not on the PCI bus. Laptops list their I2C touchpads and
// keyboards there. XIE does not drive those yet; this only finds out what a laptop has, for `hwinfo`.
int acpi_report(char* out, int max);
