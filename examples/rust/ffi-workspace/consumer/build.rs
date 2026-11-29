fn main() {
    let provider = std::env::var("AMC_PROVIDER_DIR").unwrap_or_else(|_| {
        std::env::var("DEP_AMC_DEMO_PROVIDER_LIB_DIR")
            .unwrap_or_else(|_| format!("{}/../../target/release", env!("CARGO_MANIFEST_DIR")))
    });
    let lib_name = std::env::var("DEP_AMC_DEMO_PROVIDER_LIB_NAME").unwrap_or_else(|_| "amc_demo_provider".to_string());
    println!("cargo:rustc-link-search=native={provider}");
    println!("cargo:rustc-link-lib=dylib={lib_name}");
    println!("cargo:rerun-if-env-changed=AMC_PROVIDER_DIR");
}
