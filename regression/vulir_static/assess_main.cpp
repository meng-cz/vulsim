// The application sees only the adapter API, including with a PRIVATE dependency.
int assessProject(bool sim, bool rtl);
int main() { return assessProject(EXPECT_SIM, EXPECT_RTL); }
