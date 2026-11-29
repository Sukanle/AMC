fn main() {
    // OUT_DIR is <target>/<profile>/build/<package>/<hash>/out.
    let out_dir = std::env::var("OUT_DIR").expect("OUT_DIR");
    let lib_dir = std::path::Path::new(&out_dir)
        .ancestors()
        .nth(4)
        .expect("target/<profile> directory");
    println!("cargo:lib_dir={}", lib_dir.display());
    println!("cargo:lib_name=amc_demo_provider");
    println!("cargo:rerun-if-env-changed=AMC_PROVIDER_DIR");
}
